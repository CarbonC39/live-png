#include "init/psd_extractor.h"
#include "common/logger.h"

// psd_sdk headers — see _deps/psd_sdk-src/src/Psd/
#include "Psd/Psd.h"
#include "Psd/PsdMallocAllocator.h"
#include "Psd/PsdNativeFile.h"
#include "Psd/PsdDocument.h"
#include "Psd/PsdColorMode.h"
#include "Psd/PsdLayer.h"
#include "Psd/PsdChannel.h"
#include "Psd/PsdChannelType.h"
#include "Psd/PsdLayerType.h"
#include "Psd/PsdLayerMaskSection.h"
#include "Psd/PsdParseDocument.h"
#include "Psd/PsdParseLayerMaskSection.h"
#include "Psd/PsdInterleave.h"

#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <climits>

// -------------------------------------------------------------------------------------------------------------------
// Helper: find a channel of a given type in a layer's channel array
// -------------------------------------------------------------------------------------------------------------------
static const unsigned int CHANNEL_NOT_FOUND = UINT_MAX;

static unsigned int FindChannel(psd::Layer* layer, int16_t channelType)
{
    for (unsigned int i = 0; i < layer->channelCount; ++i)
    {
        psd::Channel* ch = &layer->channels[i];
        if (ch->data && ch->type == channelType)
            return i;
    }
    return CHANNEL_NOT_FOUND;
}

// -------------------------------------------------------------------------------------------------------------------
// extract_layers — open a PSD, flatten all visible layers into RGBA interleaved data
// -------------------------------------------------------------------------------------------------------------------
RawLayerTree extract_layers(const std::string& psd_path)
{
    RawLayerTree tree;

    // --- Convert path from UTF-8 to wide string (psd_sdk uses wchar_t) ---
    // On Linux wchar_t is UTF-32; simple char-by-char widening works for ASCII paths.
    std::wstring wpath(psd_path.begin(), psd_path.end());

    // --- Open file ---
    psd::MallocAllocator allocator;
    psd::NativeFile file(&allocator);

    if (!file.OpenRead(wpath.c_str()))
    {
        LOG_ERROR("Failed to open PSD file: %s", psd_path.c_str());
        std::exit(1);
    }

    // --- Parse header / create document ---
    psd::Document* document = psd::CreateDocument(&file, &allocator);
    if (!document)
    {
        LOG_ERROR("Failed to parse PSD header: %s", psd_path.c_str());
        file.Close();
        std::exit(1);
    }

    tree.canvas_width  = static_cast<int>(document->width);
    tree.canvas_height = static_cast<int>(document->height);

    // --- Validate color mode ---
    if (document->colorMode != psd::colorMode::RGB)
    {
        LOG_ERROR("PSD is not RGB color mode (got mode %u): %s",
                  document->colorMode, psd_path.c_str());
        psd::DestroyDocument(document, &allocator);
        file.Close();
        std::exit(1);
    }

    // --- Validate bit depth ---
    if (document->bitsPerChannel != 8)
    {
        LOG_ERROR("PSD is not 8-bit per channel (got %u bpc): %s",
                  document->bitsPerChannel, psd_path.c_str());
        psd::DestroyDocument(document, &allocator);
        file.Close();
        std::exit(1);
    }

    // --- Parse layer mask section ---
    psd::LayerMaskSection* layerSection = psd::ParseLayerMaskSection(document, &file, &allocator);
    if (!layerSection)
    {
        LOG_ERROR("Failed to parse layer mask section: %s", psd_path.c_str());
        psd::DestroyDocument(document, &allocator);
        file.Close();
        std::exit(1);
    }

    // --- Iterate layers, tracking group hierarchy ---
    // PSD stores layers bottom-to-top (index 0 = bottommost).
    // Group structure is top-to-bottom: a group header (OPEN_FOLDER or
    // CLOSED_FOLDER — both are start markers, differing only in collapsed
    // state) appears ABOVE its children, and SECTION_DIVIDER marks the
    // end of the group.
    //
    // We therefore reverse-iterate (top-to-bottom) so that we encounter
    // group start markers BEFORE their children. OPEN_FOLDER/CLOSED_FOLDER
    // push onto the stack, SECTION_DIVIDER pops.
    std::vector<std::string> group_stack;

    for (int i = static_cast<int>(layerSection->layerCount) - 1; i >= 0; --i)
    {
        psd::Layer* layer = &layerSection->layers[i];

        // Both OPEN_FOLDER and CLOSED_FOLDER are group START markers.
        // The only difference is whether the folder was collapsed in PS.
        if (layer->type == psd::layerType::OPEN_FOLDER ||
            layer->type == psd::layerType::CLOSED_FOLDER)
        {
            group_stack.push_back(layer->name.c_str());
            continue;
        }
        // SECTION_DIVIDER marks the END of a group
        if (layer->type == psd::layerType::SECTION_DIVIDER)
        {
            if (!group_stack.empty()) group_stack.pop_back();
            continue;
        }

        // Build prefixed layer name: parent_group + "_" + layer_name
        std::string full_name;
        for (const auto& g : group_stack) {
            if (!full_name.empty()) full_name += "_";
            full_name += g;
        }
        if (!full_name.empty()) full_name += "_";
        full_name += layer->name.c_str();

        // Read the layer's pixel data from the file into its channel buffers
        psd::ExtractLayer(document, &file, &allocator, layer);

        // Find R, G, B and optional A channels
        const unsigned int idxR = FindChannel(layer, psd::channelType::R);
        const unsigned int idxG = FindChannel(layer, psd::channelType::G);
        const unsigned int idxB = FindChannel(layer, psd::channelType::B);
        const unsigned int idxA = FindChannel(layer, psd::channelType::TRANSPARENCY_MASK);

        // Need at least RGB to produce a meaningful layer
        if (idxR == CHANNEL_NOT_FOUND ||
            idxG == CHANNEL_NOT_FOUND ||
            idxB == CHANNEL_NOT_FOUND)
        {
            continue;
        }

        RawLayer raw;

        // Layer name — prefer ASCII name for simplicity (psd_sdk also supports
        // UTF-16 via layer->utf16Name, but that requires proper conversion on Linux)
        raw.name = std::move(full_name);

        // Layer position within the PSD canvas
        raw.pos_x   = static_cast<int>(layer->left);
        raw.pos_y   = static_cast<int>(layer->top);
        raw.width   = static_cast<int>(layer->right - layer->left);
        raw.height  = static_cast<int>(layer->bottom - layer->top);

        raw.visible = (layer->isVisible != 0);

        if (raw.width > 0 && raw.height > 0)
        {
            // Channel data after ExtractLayer is planar, stored at the layer's
            // native resolution (not expanded to canvas).  Interleave into RGBA.
            const size_t pixelCount = static_cast<size_t>(raw.width) * raw.height;

            // Allocate aligned output buffer via SDK allocator (the interleave
            // functions require 16-byte alignment on all buffers).
            uint8_t* interleaved = static_cast<uint8_t*>(
                allocator.Allocate(pixelCount * 4, 16u));

            if (interleaved)
            {
                if (idxA != CHANNEL_NOT_FOUND)
                {
                    psd::imageUtil::InterleaveRGBA(
                        static_cast<const uint8_t*>(layer->channels[idxR].data),
                        static_cast<const uint8_t*>(layer->channels[idxG].data),
                        static_cast<const uint8_t*>(layer->channels[idxB].data),
                        static_cast<const uint8_t*>(layer->channels[idxA].data),
                        interleaved,
                        static_cast<unsigned int>(raw.width),
                        static_cast<unsigned int>(raw.height));
                }
                else
                {
                    psd::imageUtil::InterleaveRGB(
                        static_cast<const uint8_t*>(layer->channels[idxR].data),
                        static_cast<const uint8_t*>(layer->channels[idxG].data),
                        static_cast<const uint8_t*>(layer->channels[idxB].data),
                        uint8_t(255),   // fully opaque fallback
                        interleaved,
                        static_cast<unsigned int>(raw.width),
                        static_cast<unsigned int>(raw.height));
                }

                raw.rgba.assign(interleaved, interleaved + pixelCount * 4);
                allocator.Free(interleaved);
            }
        }

        tree.layers.push_back(std::move(raw));
    }

    // --- Cleanup ---
    psd::DestroyLayerMaskSection(layerSection, &allocator);
    psd::DestroyDocument(document, &allocator);
    file.Close();

    LOG_INFO("Extracted %zu layers from %s (%dx%d)",
             tree.layers.size(), psd_path.c_str(),
             tree.canvas_width, tree.canvas_height);

    return tree;
}
