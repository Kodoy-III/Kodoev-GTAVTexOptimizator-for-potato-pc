#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <ragekit/ragekit.h>

namespace fs = std::filesystem;
using namespace rk;

struct ExtractStats {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t nested_archives = 0;
};

struct ExportStats {
    std::uint64_t dds_files = 0;
    std::uint64_t png_files = 0;
    std::uint64_t failed = 0;
};

struct LoadedYtd {
    TextureDictionary dictionary;
    Game game = Game::Legacy;
};

struct OptimizeStats {
    std::uint64_t resized = 0;
    std::uint64_t normal_maps_resized = 0;
    std::uint64_t below_threshold = 0;
    std::uint64_t protected_usage = 0;
    std::uint64_t unsupported_dimension = 0;
    std::uint64_t no_savings = 0;
    std::uint64_t failed = 0;
    std::uint64_t bytes_before = 0;
    std::uint64_t bytes_after = 0;
};

void print_usage() {
    std::printf(
        "GTA5Optimizer - RPF and YTD tools\n\n"
        "RPF commands:\n"
        "  GTA5Optimizer.exe <archive.rpf>\n"
        "  GTA5Optimizer.exe list <archive.rpf>\n"
        "  GTA5Optimizer.exe extract <archive.rpf> <entry-path> <output-path> [--nested]\n"
        "  GTA5Optimizer.exe extract-all <archive.rpf> <output-dir> [--nested]\n\n"
        "YTD commands:\n"
        "  GTA5Optimizer.exe ytd-info <file.ytd>\n"
        "  GTA5Optimizer.exe ytd-info-rpf <archive.rpf> <entry-path>\n"
        "  GTA5Optimizer.exe ytd-export <file.ytd> <output-dir>\n"
        "  GTA5Optimizer.exe ytd-export-rpf <archive.rpf> <entry-path> <output-dir>\n"
        "  GTA5Optimizer.exe ytd-optimize <input.ytd> <output.ytd> [threshold=128]\n"
        "  GTA5Optimizer.exe ytd-optimize-rpf <archive.rpf> <entry-path> <output.ytd> [threshold=128]\n"
        "  GTA5Optimizer.exe rpf-replace-ytd <input.rpf> <entry-path> <replacement.ytd> <output.rpf>\n"
        "  GTA5Optimizer.exe batch-optimize <input-dir> <output-dir-or-empty> [threshold=128]\n"
        "  GTA5Optimizer.exe batch-optimize-files <output-dir-or-empty> <threshold> <input.rpf>...\n"
        "  GTA5Optimizer.exe clean-hi <input.rpf> <output.rpf> [--dry-run]\n"
        "  GTA5Optimizer.exe batch-clean-hi <input-dir> <output-dir-or-empty> [--dry-run]\n"
        "  GTA5Optimizer.exe batch-clean-hi-files <output-dir-or-empty> [--dry-run] <input.rpf>...\n\n"
        "Examples:\n"
        "  GTA5Optimizer.exe ytd-info \"extracted\\ch2_02_geek.ytd\"\n"
        "  GTA5Optimizer.exe ytd-info-rpf \"E:\\GTA V\\mods\\test.rpf\" \"nested.rpf/ch2_02_dec.ytd\"\n"
        "  GTA5Optimizer.exe ytd-export \"extracted\\ch2_02_geek.ytd\" \"ytd_export\"\n"
        "  GTA5Optimizer.exe extract-all \"E:\\GTA V\\mods\\test.rpf\" \"out\" --nested\n"
        "  GTA5Optimizer.exe ytd-optimize \"input.ytd\" \"optimized.ytd\" 128\n"
        "  GTA5Optimizer.exe rpf-replace-ytd \"input.rpf\" \"nested.rpf/texture.ytd\" \"optimized.ytd\" \"output.rpf\"\n"
        "  GTA5Optimizer.exe batch-optimize \"E:\\GTA V\\mods\" \"E:\\GTA V\\optimized_mods\" 128\n"
        "  GTA5Optimizer.exe batch-optimize-files \"out\" 128 \"pack1.rpf\" \"pack2.rpf\"\n"
        "  GTA5Optimizer.exe batch-clean-hi \"E:\\GTA V\\mods\" \"E:\\GTA V\\mods_no_hi\" --dry-run\n"
        "  GTA5Optimizer.exe batch-clean-hi-files \"out\" --dry-run \"pack1.rpf\" \"pack2.rpf\"\n"
    );
}

void list_archive(const Rpf& archive, const std::string& prefix) {
    const auto& entries = archive.entries();

    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RpfEntry& entry = entries[i];
        if (entry.is_directory()) {
            continue;
        }

        const char* type = entry.is_archive()  ? "ARCHIVE" :
                           entry.is_resource() ? "RESOURCE" : "BINARY";

        std::printf("%-9s %12llu bytes  %s%s\n",
            type,
            static_cast<unsigned long long>(entry.size()),
            prefix.c_str(),
            entry.path.c_str());

        if (entry.is_archive()) {
            Rpf nested = archive.open_child(static_cast<int>(i));
            list_archive(nested, prefix + entry.path + "/");
        }
    }
}

// Reject archive path components that could escape the selected output directory
// or create invalid Windows file names.
bool is_safe_component(const std::string& name) {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    if (name.back() == '.' || name.back() == ' ') {
        return false;
    }
    constexpr const char* invalid = "<>:\"/\\|?*";
    for (unsigned char ch : name) {
        if (ch < 32 || std::string(invalid).find(static_cast<char>(ch)) != std::string::npos) {
            return false;
        }
    }
    return true;
}

void write_bytes(const fs::path& output_path, const Bytes& bytes) {
    const fs::path parent = output_path.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent);
    }

    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw Error("Cannot create output file: " + output_path.string());
    }

    if (!bytes.empty()) {
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }
    if (!output) {
        throw Error("Failed while writing output file: " + output_path.string());
    }
}

void extract_directory(
    const Rpf& archive,
    int directory_entry,
    const fs::path& output_directory,
    bool unpack_nested,
    ExtractStats& stats)
{
    fs::create_directories(output_directory);

    for (int child_index : archive.children(directory_entry)) {
        const RpfEntry& entry = archive.entries().at(static_cast<std::size_t>(child_index));

        if (!is_safe_component(entry.name)) {
            throw Error("Unsafe archive entry name refused: " + entry.name);
        }

        const fs::path destination = output_directory / fs::path(entry.name);

        if (entry.is_directory()) {
            extract_directory(archive, child_index, destination, unpack_nested, stats);
            continue;
        }

        if (entry.is_archive() && unpack_nested) {
            std::printf("[RPF] Unpacking nested archive: %s\n", destination.string().c_str());
            Rpf nested = archive.open_child(child_index);
            ++stats.nested_archives;
            extract_directory(nested, 0, destination, true, stats);
            continue;
        }

        // Nested RPFs are copied as stored. Other entries are extracted through ragekit.
        Bytes data = entry.is_archive()
            ? archive.extract_raw(child_index)
            : archive.extract(child_index);

        write_bytes(destination, data);
        ++stats.files;
        stats.bytes += static_cast<std::uint64_t>(data.size());
        std::printf("[OK] %s (%llu bytes)\n",
            destination.string().c_str(),
            static_cast<unsigned long long>(data.size()));
    }
}

void print_extract_stats(const ExtractStats& stats) {
    std::printf("\n[DONE] Extraction completed.\n");
    std::printf("Files written: %llu\n", static_cast<unsigned long long>(stats.files));
    std::printf("Bytes written: %llu\n", static_cast<unsigned long long>(stats.bytes));
    std::printf("Nested archives unpacked: %llu\n",
        static_cast<unsigned long long>(stats.nested_archives));
}

TextureDictionary load_ytd_file(const std::string& path) {
    std::printf("[YTD] Reading: %s\n", path.c_str());
    Bytes data = rsc::read_file(path);
    return read_ytd(data);
}

TextureDictionary load_ytd_from_rpf(
    const std::string& archive_path,
    const std::string& entry_path)
{
    std::printf("[RPF] Opening: %s\n", archive_path.c_str());
    Rpf archive = Rpf::open(archive_path);
    Rpf::Location location = archive.resolve(entry_path);

    if (!location.archive || location.entry < 0) {
        throw Error("YTD entry not found in archive: " + entry_path);
    }

    const RpfEntry& entry = location.archive->entries().at(
        static_cast<std::size_t>(location.entry));

    if (entry.is_directory() || entry.is_archive() || !entry.is_resource()) {
        throw Error("Selected entry is not a RAGE resource/YTD: " + entry_path);
    }

    std::printf("[YTD] Extracting resource from RPF: %s\n", entry_path.c_str());
    Bytes data = location.archive->extract(location.entry);
    return read_ytd(data);
}

void print_ytd_info(const TextureDictionary& txd) {
    std::uint64_t total_mip_bytes = 0;
    std::uint64_t total_top_rgba = 0;

    std::printf("\n================ YTD INSPECTOR ================\n");
    std::printf("Textures: %zu\n", txd.textures.size());
    std::printf("Empty texture slots: %zu\n\n", txd.empty_slots.size());
    std::printf("%-32s %11s %-10s %5s %14s %14s\n",
        "NAME", "RESOLUTION", "FORMAT", "MIPS", "MIP DATA", "TOP RGBA*");
    std::printf("%s\n", std::string(94, '-').c_str());

    for (const Texture& texture : txd.textures) {
        const std::uint64_t mip_bytes = static_cast<std::uint64_t>(texture.data.size());
        const std::uint64_t top_rgba =
            static_cast<std::uint64_t>(texture.width) *
            static_cast<std::uint64_t>(texture.height) * 4u;

        total_mip_bytes += mip_bytes;
        total_top_rgba += top_rgba;

        std::printf("%-32.32s %5ux%-5u %-10s %5u %11llu B %11llu B\n",
            texture.name.c_str(),
            static_cast<unsigned>(texture.width),
            static_cast<unsigned>(texture.height),
            texture_format_name(texture.format),
            static_cast<unsigned>(texture.levels),
            static_cast<unsigned long long>(mip_bytes),
            static_cast<unsigned long long>(top_rgba));
    }

    std::printf("%s\n", std::string(94, '-').c_str());
    std::printf("Total mip-chain data: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(total_mip_bytes),
        static_cast<double>(total_mip_bytes) / (1024.0 * 1024.0));
    std::printf("Top-level RGBA estimate*: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(total_top_rgba),
        static_cast<double>(total_top_rgba) / (1024.0 * 1024.0));
    std::printf("* RGBA estimate is width x height x 4 for each base mip only; not measured VRAM usage.\n");
}

std::string safe_texture_filename(const std::string& original, std::size_t index) {
    std::string name = original;
    constexpr const char* invalid = "<>:\"/\\|?*";

    for (char& ch : name) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (uch < 32 || std::string(invalid).find(ch) != std::string::npos) {
            ch = '_';
        }
    }

    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) {
        name.pop_back();
    }
    if (name.empty() || name == "." || name == "..") {
        name = "texture_" + std::to_string(index);
    }

    // Avoid Windows device names.
    std::string upper = name;
    std::transform(upper.begin(), upper.end(), upper.begin(),
        [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    static const std::set<std::string> reserved = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
    };
    if (reserved.count(upper) != 0) {
        name.insert(name.begin(), '_');
    }
    return name;
}

void export_ytd(const TextureDictionary& txd, const fs::path& output_directory) {
    fs::create_directories(output_directory);
    ExportStats stats;
    std::set<std::string> used_names;

    std::printf("[YTD] Export directory: %s\n", output_directory.string().c_str());
    std::printf("[YTD] Exporting DDS (stored format) and PNG (decoded RGBA)...\n\n");

    for (std::size_t i = 0; i < txd.textures.size(); ++i) {
        const Texture& texture = txd.textures[i];
        std::string base = safe_texture_filename(texture.name, i);

        std::string unique = base;
        unsigned suffix = 2;
        while (!used_names.insert(unique).second) {
            unique = base + "_" + std::to_string(suffix++);
        }

        try {
            const fs::path dds_path = output_directory / (unique + ".dds");
            write_bytes(dds_path, write_dds(texture));
            ++stats.dds_files;

            const fs::path png_path = output_directory / (unique + ".png");
            Image image = decode_texture(texture);
            write_bytes(png_path, write_png(image));
            ++stats.png_files;

            std::printf("[OK] %-32s %ux%u %s, %u mip(s)\n",
                texture.name.c_str(),
                static_cast<unsigned>(texture.width),
                static_cast<unsigned>(texture.height),
                texture_format_name(texture.format),
                static_cast<unsigned>(texture.levels));
        }
        catch (const std::exception& error) {
            ++stats.failed;
            std::fprintf(stderr, "[FAILED] %s: %s\n",
                texture.name.c_str(), error.what());
        }
    }

    std::printf("\n[DONE] YTD export completed.\n");
    std::printf("DDS written: %llu\n", static_cast<unsigned long long>(stats.dds_files));
    std::printf("PNG written: %llu\n", static_cast<unsigned long long>(stats.png_files));
    std::printf("Textures with errors: %llu\n", static_cast<unsigned long long>(stats.failed));
}


LoadedYtd load_ytd_document(const std::string& path) {
    std::printf("[YTD] Reading: %s\n", path.c_str());
    Bytes data = rsc::read_file(path);
    const rsc::Resource resource = rsc::Resource::load(data);
    LoadedYtd result;
    result.game = rsc::game_of("ytd", resource.version);
    result.dictionary = read_ytd(data);
    return result;
}

LoadedYtd load_ytd_document_from_rpf(
    const std::string& archive_path,
    const std::string& entry_path)
{
    std::printf("[RPF] Opening: %s\n", archive_path.c_str());
    Rpf archive = Rpf::open(archive_path);
    Rpf::Location location = archive.resolve(entry_path);

    if (!location.archive || location.entry < 0) {
        throw Error("YTD entry not found in archive: " + entry_path);
    }

    const RpfEntry& entry = location.archive->entries().at(
        static_cast<std::size_t>(location.entry));

    if (entry.is_directory() || entry.is_archive() || !entry.is_resource()) {
        throw Error("Selected entry is not a RAGE resource/YTD: " + entry_path);
    }

    std::printf("[YTD] Extracting resource from RPF: %s\n", entry_path.c_str());
    Bytes data = location.archive->extract(location.entry);
    const rsc::Resource resource = rsc::Resource::load(data);

    LoadedYtd result;
    result.game = rsc::game_of("ytd", resource.version);
    result.dictionary = read_ytd(data);
    return result;
}

unsigned parse_threshold(const char* text) {
    if (!text || !*text) {
        throw Error("Texture threshold cannot be empty");
    }
    std::size_t consumed = 0;
    unsigned long value = 0;
    try {
        value = std::stoul(text, &consumed, 10);
    } catch (...) {
        throw Error("Invalid texture threshold: " + std::string(text));
    }
    if (consumed != std::string(text).size() || value < 1 || value > 65535) {
        throw Error("Texture threshold must be an integer from 1 to 65535");
    }
    return static_cast<unsigned>(value);
}

void ensure_distinct_output(const fs::path& input, const fs::path& output) {
    const fs::path in_abs = fs::absolute(input).lexically_normal();
    const fs::path out_abs = fs::absolute(output).lexically_normal();
    if (in_abs == out_abs) {
        throw Error("Input and output paths must be different; the source will not be overwritten");
    }
    if (fs::exists(output)) {
        throw Error("Output already exists. Choose a new output path or move the existing file first: " + output.string());
    }
}

void save_ytd_atomically(const TextureDictionary& txd, Game game, const fs::path& output) {
    const fs::path temp = output.string() + ".gta5optimizer.tmp";
    if (fs::exists(temp)) {
        throw Error("Temporary output already exists; remove it before retrying: " + temp.string());
    }

    try {
        const Bytes data = write_ytd(txd, game);
        write_bytes(temp, data);
        fs::rename(temp, output);
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

bool is_normal_map_texture(const Texture& texture) {
    if (texture.format == TextureFormat::A8 || texture.format == TextureFormat::L8 ||
        texture.format == TextureFormat::L16 || texture.format == TextureFormat::ATI1 ||
        texture.format == TextureFormat::Unknown) {
        return false; // These formats do not carry a full RGB normal vector.
    }
    if (texture.usage() == TextureUsage::Normal) return true;

    std::string name = texture.name;
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto ends_with = [&](const std::string& suffix) {
        return name.size() >= suffix.size() &&
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    return ends_with("_n") || ends_with("_normal") || ends_with("_normalmap");
}

Image downsample_normal_map(const Image& image) {
    if (image.width == 0 || image.height == 0) {
        throw Error("cannot downsample an empty normal map");
    }

    Image output;
    output.width = std::max(1u, image.width / 2);
    output.height = std::max(1u, image.height / 2);
    output.rgba.resize(static_cast<std::size_t>(output.width) * output.height * 4);

    for (std::uint32_t y = 0; y < output.height; ++y) {
        for (std::uint32_t x = 0; x < output.width; ++x) {
            const std::uint32_t sx = std::min(x * 2, image.width - 1);
            const std::uint32_t sy = std::min(y * 2, image.height - 1);
            const std::uint32_t sx1 = std::min(sx + 1, image.width - 1);
            const std::uint32_t sy1 = std::min(sy + 1, image.height - 1);
            const std::uint32_t px[4] = {sx, sx1, sx, sx1};
            const std::uint32_t py[4] = {sy, sy, sy1, sy1};

            double nx = 0.0, ny = 0.0, nz = 0.0;
            unsigned alpha_sum = 0;
            for (int sample = 0; sample < 4; ++sample) {
                const std::uint8_t* rgba = image.px(px[sample], py[sample]);
                double vx = static_cast<double>(rgba[0]) / 127.5 - 1.0;
                double vy = static_cast<double>(rgba[1]) / 127.5 - 1.0;
                double vz = static_cast<double>(rgba[2]) / 127.5 - 1.0;
                const double length = std::sqrt(vx * vx + vy * vy + vz * vz);
                if (length > 1e-8) {
                    vx /= length;
                    vy /= length;
                    vz /= length;
                } else {
                    vx = 0.0; vy = 0.0; vz = 1.0;
                }
                nx += vx; ny += vy; nz += vz;
                alpha_sum += rgba[3];
            }

            const double average_length = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (average_length > 1e-8) {
                nx /= average_length;
                ny /= average_length;
                nz /= average_length;
            } else {
                nx = 0.0; ny = 0.0; nz = 1.0;
            }

            std::uint8_t* destination = output.px(x, y);
            destination[0] = static_cast<std::uint8_t>(std::clamp(std::lround((nx * 0.5 + 0.5) * 255.0), 0l, 255l));
            destination[1] = static_cast<std::uint8_t>(std::clamp(std::lround((ny * 0.5 + 0.5) * 255.0), 0l, 255l));
            destination[2] = static_cast<std::uint8_t>(std::clamp(std::lround((nz * 0.5 + 0.5) * 255.0), 0l, 255l));
            destination[3] = static_cast<std::uint8_t>((alpha_sum + 2u) / 4u);
        }
    }
    return output;
}

Texture encode_texture_with_normal_mips(
    const Image& base,
    TextureFormat format,
    const std::string& name,
    std::uint32_t requested_levels)
{
    std::uint32_t max_levels = 1;
    for (std::uint32_t w = base.width, h = base.height;
         w > 1 || h > 1;
         w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
        ++max_levels;
    }
    const std::uint32_t levels = requested_levels == 0
        ? max_levels : std::min(requested_levels, max_levels);

    Image current = base;
    Texture result = encode_texture(current, format, name, 1);
    for (std::uint32_t level = 1; level < levels; ++level) {
        current = downsample_normal_map(current);
        Texture encoded_level = encode_texture(current, format, name, 1);
        result.data.insert(result.data.end(), encoded_level.data.begin(), encoded_level.data.end());
    }
    result.levels = static_cast<std::uint8_t>(levels);
    return result;
}

OptimizeStats optimize_ytd_dictionary(TextureDictionary& txd, unsigned threshold, bool verbose = true) {
    OptimizeStats stats;

    if (verbose) {
        std::printf("\n================ YTD OPTIMIZER ================\n");
        std::printf("Textures: %zu\n", txd.textures.size());
        std::printf("Resize policy: one 50%% downsample when either dimension > %u\n", threshold);
        std::printf("Mipmaps: rebuild existing mip count (limited by resized dimensions)\n");
        std::printf("Texture format: preserve original format\n\n");
    }

    for (Texture& original : txd.textures) {
        stats.bytes_before += static_cast<std::uint64_t>(original.data.size());
        stats.bytes_after += static_cast<std::uint64_t>(original.data.size());

        if (original.width <= threshold && original.height <= threshold) {
            ++stats.below_threshold;
            continue;
        }

        if (original.usage() == TextureUsage::DoNotOptimize ||
            original.usage() == TextureUsage::SkipProcessing) {
            ++stats.protected_usage;
            if (verbose) std::printf("[SKIP] %-32.32s protected usage flag\n", original.name.c_str());
            continue;
        }

        if (original.depth != 1 || (original.gen9 && original.gen9->dimension != 1)) {
            ++stats.unsupported_dimension;
            if (verbose) std::printf("[SKIP] %-32.32s non-2D texture (depth=%u)\n",
                original.name.c_str(), static_cast<unsigned>(original.depth));
            continue;
        }

        if (original.format == TextureFormat::Unknown) {
            ++stats.failed;
            if (verbose) std::printf("[SKIP] %-32.32s unknown texture format\n", original.name.c_str());
            continue;
        }

        try {
            const unsigned old_width = original.width;
            const unsigned old_height = original.height;
            const std::uint64_t old_bytes = static_cast<std::uint64_t>(original.data.size());

            Image base = decode_texture(original, 0);
            const bool normal_map = is_normal_map_texture(original);
            Image half = normal_map ? downsample_normal_map(base) : downsample(base);

            // Normal maps need vector-aware filtering at every mip level: average unit
            // vectors, then normalize again. Other maps keep the ordinary box filter.
            Texture encoded = normal_map
                ? encode_texture_with_normal_mips(half, original.format, original.name, original.levels)
                : encode_texture(half, original.format, original.name, original.levels);

            // Retain texture metadata that encode_texture intentionally initializes to defaults.
            encoded.depth = original.depth;
            encoded.usage_data = original.usage_data;
            encoded.extra_flags = original.extra_flags;
            encoded.unk32 = original.unk32;
            encoded.gen9 = original.gen9;

            if (original.gen9) {
                // Enhanced stores a five-bit mip-related field at bits 19..23.
                const std::uint32_t mip_field = encoded.levels > 1 ? 16u : 6u;
                encoded.usage_data = (encoded.usage_data & ~(0x1Fu << 19)) | (mip_field << 19);
            } else {
                // Legacy stores the rounded physical texture size in bits 7..26.
                const std::uint64_t rounded = (static_cast<std::uint64_t>(encoded.data.size()) + 4095u) & ~std::uint64_t(4095u);
                encoded.usage_data = (encoded.usage_data & ~0x07FFFF80u) |
                    (static_cast<std::uint32_t>(rounded) & 0x07FFFF80u);
            }

            const std::uint64_t new_bytes = static_cast<std::uint64_t>(encoded.data.size());
            if (new_bytes >= old_bytes) {
                ++stats.no_savings;
                if (verbose) std::printf("[KEEP] %-32.32s %ux%u %s (encoded data was not smaller)\n",
                    original.name.c_str(), old_width, old_height,
                    texture_format_name(original.format));
                continue;
            }

            original = std::move(encoded);
            ++stats.resized;
            if (normal_map) ++stats.normal_maps_resized;
            stats.bytes_after -= old_bytes;
            stats.bytes_after += new_bytes;

            if (verbose) std::printf("%s %-32.32s %ux%u -> %ux%u  %-12s  %llu -> %llu bytes\n",
                normal_map ? "[OK NORMAL]" : "[OK]",
                original.name.c_str(), old_width, old_height,
                static_cast<unsigned>(original.width), static_cast<unsigned>(original.height),
                texture_format_name(original.format),
                static_cast<unsigned long long>(old_bytes),
                static_cast<unsigned long long>(new_bytes));
        }
        catch (const std::exception& error) {
            ++stats.failed;
            if (verbose) std::fprintf(stderr, "[FAILED] %s: %s\n", original.name.c_str(), error.what());
        }
    }

    return stats;
}

void print_optimize_stats(const OptimizeStats& stats) {
    const std::uint64_t saved = stats.bytes_before >= stats.bytes_after
        ? stats.bytes_before - stats.bytes_after : 0;
    const double percent = stats.bytes_before == 0 ? 0.0
        : (100.0 * static_cast<double>(saved) / static_cast<double>(stats.bytes_before));

    std::printf("\n[DONE] YTD optimization pass completed.\n");
    std::printf("Textures resized: %llu\n", static_cast<unsigned long long>(stats.resized));
    std::printf("Normal maps resized with vector filtering: %llu\n", static_cast<unsigned long long>(stats.normal_maps_resized));
    std::printf("Below threshold: %llu\n", static_cast<unsigned long long>(stats.below_threshold));
    std::printf("Protected by usage flag: %llu\n", static_cast<unsigned long long>(stats.protected_usage));
    std::printf("Non-2D textures skipped: %llu\n", static_cast<unsigned long long>(stats.unsupported_dimension));
    std::printf("No size benefit: %llu\n", static_cast<unsigned long long>(stats.no_savings));
    std::printf("Errors / unsupported formats: %llu\n", static_cast<unsigned long long>(stats.failed));
    std::printf("Texture data before: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(stats.bytes_before),
        static_cast<double>(stats.bytes_before) / (1024.0 * 1024.0));
    std::printf("Texture data after:  %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(stats.bytes_after),
        static_cast<double>(stats.bytes_after) / (1024.0 * 1024.0));
    std::printf("Texture data saved:  %llu bytes (%.2f MiB, %.2f%%)\n",
        static_cast<unsigned long long>(saved),
        static_cast<double>(saved) / (1024.0 * 1024.0), percent);
}

std::string lowercase_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string normalize_archive_entry_path(std::string value) {
    for (char& ch : value) {
        if (ch == '\\') ch = '/';
    }
    return value;
}

const char* rpf_encryption_name(RpfEncryption encryption) {
    switch (encryption) {
        case RpfEncryption::None: return "None";
        case RpfEncryption::Open: return "OPEN";
        case RpfEncryption::Aes:  return "AES";
        case RpfEncryption::Ng:   return "NG";
        default: return "Unknown";
    }
}

// Follow any nested .rpf components and return the builder that owns the final file.
RpfBuilder* resolve_nested_builder(RpfBuilder& root, std::string& remaining_path) {
    RpfBuilder* target = &root;

    for (;;) {
        const std::string lowered = lowercase_ascii(remaining_path);
        const std::size_t marker = lowered.find(".rpf/");
        if (marker == std::string::npos) {
            break;
        }

        const std::string nested_path = remaining_path.substr(0, marker + 4);
        RpfBuilder* nested = target->nested(nested_path);
        if (!nested) {
            throw Error("Cannot locate nested archive in builder: " + nested_path);
        }

        target = nested;
        remaining_path = remaining_path.substr(marker + 5);
    }

    if (remaining_path.empty()) {
        throw Error("The entry path ends at a nested archive; a .ytd file is required");
    }
    return target;
}

void replace_ytd_in_rpf(
    const fs::path& input_archive_path,
    const std::string& requested_entry_path,
    const fs::path& replacement_ytd_path,
    const fs::path& output_archive_path)
{
    ensure_distinct_output(input_archive_path, output_archive_path);
    if (!fs::exists(input_archive_path) || !fs::is_regular_file(input_archive_path)) {
        throw Error("Input RPF does not exist or is not a regular file: " + input_archive_path.string());
    }
    if (!fs::exists(replacement_ytd_path) || !fs::is_regular_file(replacement_ytd_path)) {
        throw Error("Replacement YTD does not exist or is not a regular file: " + replacement_ytd_path.string());
    }
    if (lowercase_ascii(replacement_ytd_path.extension().string()) != ".ytd") {
        throw Error("Replacement file must have a .ytd extension");
    }

    std::string entry_path = normalize_archive_entry_path(requested_entry_path);
    if (lowercase_ascii(fs::path(entry_path).extension().string()) != ".ytd") {
        throw Error("Target archive entry must have a .ytd extension");
    }

    std::printf("[RPF] Opening source archive: %s\n", input_archive_path.string().c_str());
    Rpf source = Rpf::open(input_archive_path.string());
    const Rpf::Location source_location = source.resolve(entry_path);
    if (!source_location.archive || source_location.entry < 0) {
        throw Error("Target YTD was not found in the source RPF: " + entry_path);
    }

    const RpfEntry& source_entry = source_location.archive->entries().at(
        static_cast<std::size_t>(source_location.entry));
    if (source_entry.is_directory() || source_entry.is_archive() || !source_entry.is_resource()) {
        throw Error("Target entry is not a RAGE resource: " + entry_path);
    }

    // Validate both files as readable YTD resources and ensure the edition/version is unchanged.
    const Bytes original_ytd_bytes = source_location.archive->extract(source_location.entry);
    const rsc::Resource original_resource = rsc::Resource::load(original_ytd_bytes);
    const TextureDictionary original_dictionary = read_ytd(original_ytd_bytes);

    const Bytes replacement_bytes = rsc::read_file(replacement_ytd_path.string());
    if (!rsc::Resource::is_resource(replacement_bytes)) {
        throw Error("Replacement file is not a valid RSC7 resource: " + replacement_ytd_path.string());
    }
    const rsc::Resource replacement_resource = rsc::Resource::load(replacement_bytes);
    const TextureDictionary replacement_dictionary = read_ytd(replacement_bytes);

    if (original_resource.version != replacement_resource.version) {
        throw Error("YTD resource version mismatch. Source version=" +
            std::to_string(original_resource.version) + ", replacement version=" +
            std::to_string(replacement_resource.version));
    }

    std::printf("[YTD] Target: %s\n", entry_path.c_str());
    std::printf("[YTD] Original textures: %zu\n", original_dictionary.textures.size());
    std::printf("[YTD] Replacement textures: %zu\n", replacement_dictionary.textures.size());
    std::printf("[RPF] Source encryption: %s\n", rpf_encryption_name(source.encryption()));

    const bool edits_nested_archive = lowercase_ascii(entry_path).find(".rpf/") != std::string::npos;
    RpfBuilder builder = RpfBuilder::from_archive(
        source,
        edits_nested_archive ? RpfBuilder::Nested::Rewrite : RpfBuilder::Nested::Keep);

    std::string remaining_path = entry_path;
    RpfBuilder* target_builder = resolve_nested_builder(builder, remaining_path);
    if (!target_builder->exists(remaining_path) || target_builder->is_directory(remaining_path)) {
        throw Error("Target entry is not present as a file in the archive builder: " + remaining_path);
    }

    // add_file replaces an existing entry; RSC7 data is automatically stored as a resource entry.
    target_builder->add_file(remaining_path, replacement_bytes);

    fs::path parent = output_archive_path.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent);
    }

    const fs::path temporary_path = output_archive_path.string() + ".gta5optimizer.tmp";
    if (fs::exists(temporary_path)) {
        throw Error("Temporary archive already exists; remove it before retrying: " + temporary_path.string());
    }

    try {
        RpfWriteOptions write_options;
        write_options.encryption = source.encryption();
        // NG keys depend on the archive's final filename. Use the output filename even though
        // the builder writes to a temporary path before the final rename.
        write_options.name = output_archive_path.filename().string();

        builder.save(temporary_path.string(), write_options);

        // Reopen the temporary archive in memory with its final name. This also verifies NG
        // archives correctly even though the temporary disk filename has an extra suffix.
        Bytes verification_bytes = rsc::read_file(temporary_path.string());
        Rpf verification = Rpf::open_memory(std::move(verification_bytes), write_options.name);
        if (verification.encryption() != source.encryption()) {
            throw Error("Verification failed: output archive encryption does not match source");
        }

        const Rpf::Location verified_location = verification.resolve(entry_path);
        if (!verified_location.archive || verified_location.entry < 0) {
            throw Error("Verification failed: replaced YTD cannot be found in output archive");
        }
        const RpfEntry& verified_entry = verified_location.archive->entries().at(
            static_cast<std::size_t>(verified_location.entry));
        if (!verified_entry.is_resource()) {
            throw Error("Verification failed: replaced entry is no longer a resource");
        }

        const Bytes verified_ytd_bytes = verified_location.archive->extract(verified_location.entry);
        const rsc::Resource verified_resource = rsc::Resource::load(verified_ytd_bytes);
        const TextureDictionary verified_dictionary = read_ytd(verified_ytd_bytes);
        if (verified_resource.version != replacement_resource.version ||
            verified_dictionary.textures.size() != replacement_dictionary.textures.size()) {
            throw Error("Verification failed: extracted YTD metadata differs from replacement");
        }

        fs::rename(temporary_path, output_archive_path);
    }
    catch (...) {
        std::error_code ignored;
        fs::remove(temporary_path, ignored);
        throw;
    }

    const std::uintmax_t input_size = fs::file_size(input_archive_path);
    const std::uintmax_t output_size = fs::file_size(output_archive_path);
    std::printf("\n[DONE] RPF rebuild completed and verified.\n");
    std::printf("Output: %s\n", output_archive_path.string().c_str());
    std::printf("Archive encryption: %s\n", rpf_encryption_name(source.encryption()));
    std::printf("Source archive size: %llu bytes\n", static_cast<unsigned long long>(input_size));
    std::printf("Output archive size: %llu bytes\n", static_cast<unsigned long long>(output_size));
    if (input_size >= output_size) {
        const std::uintmax_t saved = input_size - output_size;
        std::printf("Archive size saved: %llu bytes (%.2f MiB)\n",
            static_cast<unsigned long long>(saved),
            static_cast<double>(saved) / (1024.0 * 1024.0));
    } else {
        const std::uintmax_t added = output_size - input_size;
        std::printf("Archive size change: +%llu bytes (%.2f MiB)\n",
            static_cast<unsigned long long>(added),
            static_cast<double>(added) / (1024.0 * 1024.0));
    }
    std::printf("[INFO] Original archive was not modified.\n");
}


struct BatchStats {
    std::uint64_t archives_found = 0;
    std::uint64_t archives_written = 0;
    std::uint64_t archives_no_ytd = 0;
    std::uint64_t archives_no_changes = 0;
    std::uint64_t archives_existing_output = 0;
    std::uint64_t archives_failed = 0;
    std::uint64_t ytd_found = 0;
    std::uint64_t ytd_changed = 0;
    std::uint64_t ytd_failed = 0;
    std::uint64_t textures_failed = 0;
    std::uint64_t textures_resized = 0;
    std::uint64_t normal_maps_resized = 0;
    std::uint64_t texture_bytes_before = 0;
    std::uint64_t texture_bytes_after = 0;
    std::uint64_t archive_bytes_before = 0;
    std::uint64_t archive_bytes_after = 0;
};

struct TextureCheck {
    std::string name;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    TextureFormat format = TextureFormat::Unknown;
    std::uint8_t levels = 0;
    std::size_t data_size = 0;
};

struct YtdPatch {
    std::string entry_path;
    Bytes bytes;
    int resource_version = 0;
    std::vector<TextureCheck> expected_textures;
    std::size_t expected_empty_slots = 0;
};

void collect_ytd_paths_recursive(
    const Rpf& archive,
    const std::string& prefix,
    std::vector<std::string>& ytd_paths,
    unsigned depth = 0)
{
    if (depth > 32) {
        throw Error("Nested RPF depth exceeds the safety limit of 32");
    }

    const auto& entries = archive.entries();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RpfEntry& entry = entries[i];
        if (entry.is_directory()) continue;

        if (entry.is_archive()) {
            Rpf nested = archive.open_child(static_cast<int>(i));
            collect_ytd_paths_recursive(nested, prefix + entry.path + "/", ytd_paths, depth + 1);
            continue;
        }

        if (entry.is_resource() && lowercase_ascii(fs::path(entry.name).extension().string()) == ".ytd") {
            ytd_paths.push_back(prefix + entry.path);
        }
    }
}

bool path_is_same_or_inside(const fs::path& candidate, const fs::path& parent) {
    std::string c = lowercase_ascii(fs::absolute(candidate).lexically_normal().generic_string());
    std::string p = lowercase_ascii(fs::absolute(parent).lexically_normal().generic_string());
    if (c == p) return true;
    if (!p.empty() && p.back() != '/') p.push_back('/');
    return c.rfind(p, 0) == 0;
}

bool paths_are_equal(const fs::path& a, const fs::path& b) {
    return lowercase_ascii(fs::absolute(a).lexically_normal().generic_string()) ==
           lowercase_ascii(fs::absolute(b).lexically_normal().generic_string());
}

// Pick a destination that never overwrites an existing archive. The first
// collision becomes name_2.rpf, then name_3.rpf, and so on. The reserved set
// also protects against duplicate basenames selected in the same batch.
fs::path make_unique_output_path(
    const fs::path& desired_path,
    std::set<std::string>& reserved_paths)
{
    const auto path_key = [](const fs::path& path) {
        return lowercase_ascii(fs::absolute(path).lexically_normal().generic_string());
    };

    fs::path candidate = desired_path;
    unsigned suffix = 2;
    for (;;) {
        std::error_code exists_error;
        const bool exists = fs::exists(candidate, exists_error);
        if (exists_error) {
            throw Error("Cannot check output path " + candidate.string() + ": " + exists_error.message());
        }
        const fs::path temporary_path = candidate.string() + ".gta5optimizer.tmp";
        const bool temporary_exists = fs::exists(temporary_path, exists_error);
        if (exists_error) {
            throw Error("Cannot check temporary output path " + temporary_path.string() + ": " + exists_error.message());
        }

        const std::string key = path_key(candidate);
        if (!exists && !temporary_exists && reserved_paths.insert(key).second) {
            return candidate;
        }

        const std::string numbered_name = desired_path.stem().string() + "_" +
            std::to_string(suffix++) + desired_path.extension().string();
        candidate = desired_path.parent_path() / numbered_name;
    }
}

std::vector<fs::path> find_rpf_files(const fs::path& input_directory) {
    std::vector<fs::path> result;
    std::error_code ec;
    fs::recursive_directory_iterator it(
        input_directory,
        fs::directory_options::skip_permission_denied,
        ec);
    const fs::recursive_directory_iterator end;

    if (ec) {
        throw Error("Cannot scan input directory: " + input_directory.string() + ": " + ec.message());
    }

    while (it != end) {
        const fs::directory_entry current = *it;
        std::error_code status_ec;
        if (current.is_symlink(status_ec)) {
            if (current.is_directory(status_ec)) it.disable_recursion_pending();
        } else if (current.is_regular_file(status_ec) &&
                   lowercase_ascii(current.path().extension().string()) == ".rpf") {
            result.push_back(current.path());
        }

        it.increment(ec);
        if (ec) {
            std::fprintf(stderr, "[WARN] Directory scan issue: %s\n", ec.message().c_str());
            ec.clear();
        }
    }

    std::sort(result.begin(), result.end());
    return result;
}

void add_optimize_stats(OptimizeStats& total, const OptimizeStats& item) {
    total.resized += item.resized;
    total.normal_maps_resized += item.normal_maps_resized;
    total.below_threshold += item.below_threshold;
    total.protected_usage += item.protected_usage;
    total.unsupported_dimension += item.unsupported_dimension;
    total.no_savings += item.no_savings;
    total.failed += item.failed;
    total.bytes_before += item.bytes_before;
    total.bytes_after += item.bytes_after;
}

std::vector<TextureCheck> make_texture_checks(const TextureDictionary& txd) {
    std::vector<TextureCheck> checks;
    checks.reserve(txd.textures.size());
    for (const Texture& texture : txd.textures) {
        checks.push_back(TextureCheck{
            texture.name, texture.width, texture.height, texture.format,
            texture.levels, texture.data.size()
        });
    }
    return checks;
}

bool verify_texture_checks(const TextureDictionary& actual, const YtdPatch& expected) {
    if (actual.empty_slots.size() != expected.expected_empty_slots ||
        actual.textures.size() != expected.expected_textures.size()) {
        return false;
    }
    for (std::size_t i = 0; i < actual.textures.size(); ++i) {
        const Texture& a = actual.textures[i];
        const TextureCheck& e = expected.expected_textures[i];
        if (a.name != e.name || a.width != e.width || a.height != e.height ||
            a.format != e.format || a.levels != e.levels || a.data.size() != e.data_size) {
            return false;
        }
    }
    return true;
}

bool optimize_one_archive(
    const fs::path& input_archive_path,
    const fs::path& output_archive_path,
    unsigned threshold,
    BatchStats& batch)
{
    std::printf("\n============================================================\n");
    std::printf("[RPF] %s\n", input_archive_path.string().c_str());

    if (fs::exists(output_archive_path)) {
        std::printf("[SKIP] Output already exists: %s\n", output_archive_path.string().c_str());
        ++batch.archives_existing_output;
        return false;
    }

    Rpf source = Rpf::open(input_archive_path.string());
    std::vector<std::string> ytd_paths;
    collect_ytd_paths_recursive(source, "", ytd_paths);
    std::sort(ytd_paths.begin(), ytd_paths.end());

    if (ytd_paths.empty()) {
        std::printf("[SKIP] No YTD resources found.\n");
        ++batch.archives_no_ytd;
        return false;
    }

    std::printf("[SCAN] YTD resources found: %zu\n", ytd_paths.size());
    std::vector<YtdPatch> patches;
    OptimizeStats archive_opt_stats;

    for (const std::string& ytd_path : ytd_paths) {
        ++batch.ytd_found;
        try {
            const Rpf::Location location = source.resolve(ytd_path);
            if (!location.archive || location.entry < 0) {
                throw Error("YTD path could not be resolved: " + ytd_path);
            }

            const RpfEntry& entry = location.archive->entries().at(
                static_cast<std::size_t>(location.entry));
            if (!entry.is_resource() || entry.is_directory() || entry.is_archive()) {
                throw Error("Entry is not a RAGE resource: " + ytd_path);
            }

            Bytes source_bytes = location.archive->extract(location.entry);
            const rsc::Resource resource = rsc::Resource::load(source_bytes);
            const Game game = rsc::game_of("ytd", resource.version);
            TextureDictionary dictionary = read_ytd(source_bytes);

            OptimizeStats current = optimize_ytd_dictionary(dictionary, threshold, false);
            add_optimize_stats(archive_opt_stats, current);

            const std::uint64_t saved = current.bytes_before >= current.bytes_after
                ? current.bytes_before - current.bytes_after : 0;

            if (current.resized == 0 || saved == 0) {
                std::printf("[KEEP] %s (no eligible texture changes)\n", ytd_path.c_str());
                continue;
            }

            YtdPatch patch;
            patch.entry_path = ytd_path;
            patch.resource_version = resource.version;
            patch.expected_textures = make_texture_checks(dictionary);
            patch.expected_empty_slots = dictionary.empty_slots.size();
            patch.bytes = write_ytd(dictionary, game);
            patches.push_back(std::move(patch));

            std::printf("[YTD] %s | resized %llu texture(s), saved %.2f MiB\n",
                ytd_path.c_str(),
                static_cast<unsigned long long>(current.resized),
                static_cast<double>(saved) / (1024.0 * 1024.0));
        }
        catch (const std::exception& error) {
            ++batch.ytd_failed;
            std::fprintf(stderr, "[YTD ERROR] %s: %s\n", ytd_path.c_str(), error.what());
            // Keep scanning the rest of this archive. A single broken YTD should not discard other work.
        }
    }

    if (patches.empty()) {
        std::printf("[SKIP] No YTD in this archive produced a smaller texture dictionary.\n");
        ++batch.archives_no_changes;
        return false;
    }

    // Rewrite mode exposes all nested archives as builders, allowing paths such as
    // "nested.rpf/folder/textures.ytd" to be replaced in one parent rebuild.
    std::printf("[RPF] Rebuilding nested archives recursively; their output encryption follows the parent archive (%s).\n",
        rpf_encryption_name(source.encryption()));
    RpfBuilder builder = RpfBuilder::from_archive(source, RpfBuilder::Nested::Rewrite);
    for (YtdPatch& patch : patches) {
        std::string remaining = patch.entry_path;
        RpfBuilder* target = resolve_nested_builder(builder, remaining);
        if (!target->exists(remaining) || target->is_directory(remaining)) {
            throw Error("Builder cannot find YTD entry: " + patch.entry_path);
        }
        target->add_file(remaining, std::move(patch.bytes));
    }

    const fs::path parent = output_archive_path.parent_path();
    if (!parent.empty()) fs::create_directories(parent);

    const fs::path temporary_path = output_archive_path.string() + ".gta5optimizer.tmp";
    if (fs::exists(temporary_path)) {
        throw Error("Temporary output already exists: " + temporary_path.string());
    }

    try {
        RpfWriteOptions options;
        options.encryption = source.encryption();
        options.name = output_archive_path.filename().string();
        builder.save(temporary_path.string(), options);

        Bytes verify_bytes = rsc::read_file(temporary_path.string());
        Rpf verify = Rpf::open_memory(std::move(verify_bytes), options.name);
        if (verify.encryption() != source.encryption()) {
            throw Error("Output archive encryption differs from source archive");
        }

        for (const YtdPatch& patch : patches) {
            const Rpf::Location location = verify.resolve(patch.entry_path);
            if (!location.archive || location.entry < 0) {
                throw Error("Verification cannot find rebuilt YTD: " + patch.entry_path);
            }
            const RpfEntry& entry = location.archive->entries().at(
                static_cast<std::size_t>(location.entry));
            if (!entry.is_resource()) {
                throw Error("Verification says rebuilt YTD is no longer a resource: " + patch.entry_path);
            }
            const Bytes data = location.archive->extract(location.entry);
            const rsc::Resource resource = rsc::Resource::load(data);
            const TextureDictionary dictionary = read_ytd(data);
            if (resource.version != patch.resource_version || !verify_texture_checks(dictionary, patch)) {
                throw Error("Rebuilt YTD verification mismatch: " + patch.entry_path);
            }
        }

        fs::rename(temporary_path, output_archive_path);
    }
    catch (...) {
        std::error_code ignored;
        fs::remove(temporary_path, ignored);
        throw;
    }

    const std::uintmax_t source_size = fs::file_size(input_archive_path);
    const std::uintmax_t output_size = fs::file_size(output_archive_path);
    batch.archive_bytes_before += source_size;
    batch.archive_bytes_after += output_size;
    batch.textures_resized += archive_opt_stats.resized;
    batch.normal_maps_resized += archive_opt_stats.normal_maps_resized;
    batch.textures_failed += archive_opt_stats.failed;
    batch.texture_bytes_before += archive_opt_stats.bytes_before;
    batch.texture_bytes_after += archive_opt_stats.bytes_after;
    batch.ytd_changed += patches.size();
    ++batch.archives_written;

    std::printf("[DONE] Rebuilt and verified: %s\n", output_archive_path.string().c_str());
    std::printf("[RPF] %llu -> %llu bytes",
        static_cast<unsigned long long>(source_size),
        static_cast<unsigned long long>(output_size));
    if (source_size >= output_size) {
        const std::uintmax_t saved = source_size - output_size;
        std::printf(" (saved %llu bytes, %.2f%%)\n",
            static_cast<unsigned long long>(saved),
            source_size ? 100.0 * static_cast<double>(saved) / static_cast<double>(source_size) : 0.0);
    } else {
        std::printf(" (grew by %llu bytes)\n",
            static_cast<unsigned long long>(output_size - source_size));
    }
    std::printf("[INFO] Original archive was not modified.\n");
    return true;
}

int batch_optimize_directory(
    const fs::path& input_directory,
    const fs::path& output_directory,
    unsigned threshold)
{
    if (!fs::exists(input_directory) || !fs::is_directory(input_directory)) {
        throw Error("Input path is not an existing directory: " + input_directory.string());
    }

    if (!output_directory.empty()) {
        const bool same_directory = paths_are_equal(input_directory, output_directory);
        if (!same_directory &&
            (path_is_same_or_inside(output_directory, input_directory) ||
             path_is_same_or_inside(input_directory, output_directory))) {
            throw Error("Input and output directories must be separate, or exactly the same directory");
        }
    }

    std::printf("================ BATCH OPTIMIZER ================\n");
    std::printf("Input: %s\n", fs::absolute(input_directory).string().c_str());
    if (output_directory.empty()) {
        std::printf("Output: beside each source archive (automatic numbered names)\n");
    } else {
        std::printf("Output: %s\n", fs::absolute(output_directory).string().c_str());
    }
    std::printf("Texture threshold: %u\n", threshold);
    std::printf("Scan mode: recursive RPF search, including nested RPF contents\n");
    std::printf("Safety: source archives are read-only; existing outputs are never overwritten\n\n");

    const std::vector<fs::path> archives = find_rpf_files(input_directory);
    BatchStats stats;
    stats.archives_found = archives.size();
    std::printf("[SCAN] RPF files found on disk: %llu\n",
        static_cast<unsigned long long>(stats.archives_found));

    std::set<std::string> reserved_outputs;
    for (const fs::path& input_archive : archives) {
        std::error_code relative_ec;
        const fs::path relative = fs::relative(input_archive, input_directory, relative_ec);
        if (relative_ec || relative.empty() || relative.is_absolute()) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[FAILED] Cannot determine relative path for %s\n",
                input_archive.string().c_str());
            continue;
        }

        const fs::path desired_output = output_directory.empty()
            ? input_archive : output_directory / relative;
        try {
            const fs::path output_archive = make_unique_output_path(desired_output, reserved_outputs);
            optimize_one_archive(input_archive, output_archive, threshold, stats);
        }
        catch (const std::exception& error) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[ARCHIVE ERROR] %s: %s\n",
                input_archive.string().c_str(), error.what());
        }
    }

    const std::uint64_t texture_saved = stats.texture_bytes_before >= stats.texture_bytes_after
        ? stats.texture_bytes_before - stats.texture_bytes_after : 0;
    const double texture_percent = stats.texture_bytes_before
        ? 100.0 * static_cast<double>(texture_saved) / static_cast<double>(stats.texture_bytes_before)
        : 0.0;

    std::printf("\n================ BATCH SUMMARY ================\n");
    std::printf("RPF files found: %llu\n", static_cast<unsigned long long>(stats.archives_found));
    std::printf("RPF files rebuilt: %llu\n", static_cast<unsigned long long>(stats.archives_written));
    std::printf("Skipped (no YTD): %llu\n", static_cast<unsigned long long>(stats.archives_no_ytd));
    std::printf("Skipped (no texture changes): %llu\n", static_cast<unsigned long long>(stats.archives_no_changes));
    std::printf("Skipped (output exists): %llu\n", static_cast<unsigned long long>(stats.archives_existing_output));
    std::printf("Archive failures: %llu\n", static_cast<unsigned long long>(stats.archives_failed));
    std::printf("YTD resources found: %llu\n", static_cast<unsigned long long>(stats.ytd_found));
    std::printf("YTD resources changed: %llu\n", static_cast<unsigned long long>(stats.ytd_changed));
    std::printf("YTD read/parse errors: %llu\n", static_cast<unsigned long long>(stats.ytd_failed));
    std::printf("Textures resized: %llu\n", static_cast<unsigned long long>(stats.textures_resized));
    std::printf("Normal maps resized with vector filtering: %llu\n", static_cast<unsigned long long>(stats.normal_maps_resized));
    std::printf("Texture encode errors: %llu\n", static_cast<unsigned long long>(stats.textures_failed));
    std::printf("Texture data saved: %llu bytes (%.2f MiB, %.2f%%)\n",
        static_cast<unsigned long long>(texture_saved),
        static_cast<double>(texture_saved) / (1024.0 * 1024.0), texture_percent);
    std::printf("Archive bytes (rebuilt files only): %llu -> %llu\n",
        static_cast<unsigned long long>(stats.archive_bytes_before),
        static_cast<unsigned long long>(stats.archive_bytes_after));
    std::printf("[DONE] Batch scan complete. Source directory was not modified.\n");

    return stats.archives_failed == 0 ? 0 : 1;
}


int batch_optimize_files(
    const fs::path& output_directory,
    const std::vector<fs::path>& input_files,
    unsigned threshold)
{
    if (input_files.empty()) {
        throw Error("No input RPF files were provided");
    }

    std::printf("================ SELECTED-FILE OPTIMIZER ================\n");
    if (output_directory.empty()) {
        std::printf("Output: beside each source archive (automatic numbered names)\n");
    } else {
        std::printf("Output: %s\n", fs::absolute(output_directory).string().c_str());
    }
    std::printf("Texture threshold: %u\n", threshold);
    std::printf("Scan mode: selected RPF files only; nested RPF contents are scanned recursively\n");
    std::printf("Safety: source archives are read-only; existing outputs are never overwritten\n\n");

    BatchStats stats;
    stats.archives_found = input_files.size();
    std::set<std::string> reserved_outputs;

    for (const fs::path& input_archive : input_files) {
        try {
            if (!fs::exists(input_archive) || !fs::is_regular_file(input_archive)) {
                throw Error("Input is not an existing regular file: " + input_archive.string());
            }
            if (lowercase_ascii(input_archive.extension().string()) != ".rpf") {
                throw Error("Input file must have a .rpf extension: " + input_archive.string());
            }

            const fs::path desired_output = output_directory.empty()
                ? input_archive : output_directory / input_archive.filename();
            const fs::path output_archive = make_unique_output_path(desired_output, reserved_outputs);
            optimize_one_archive(input_archive, output_archive, threshold, stats);
        }
        catch (const std::exception& error) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[ARCHIVE ERROR] %s: %s\n",
                input_archive.string().c_str(), error.what());
        }
    }

    const std::uint64_t texture_saved = stats.texture_bytes_before >= stats.texture_bytes_after
        ? stats.texture_bytes_before - stats.texture_bytes_after : 0;
    const double texture_percent = stats.texture_bytes_before
        ? 100.0 * static_cast<double>(texture_saved) / static_cast<double>(stats.texture_bytes_before)
        : 0.0;

    std::printf("\n================ SELECTED-FILE SUMMARY ================\n");
    std::printf("RPF files selected: %llu\n", static_cast<unsigned long long>(stats.archives_found));
    std::printf("RPF files rebuilt: %llu\n", static_cast<unsigned long long>(stats.archives_written));
    std::printf("Skipped (no YTD): %llu\n", static_cast<unsigned long long>(stats.archives_no_ytd));
    std::printf("Skipped (no texture changes): %llu\n", static_cast<unsigned long long>(stats.archives_no_changes));
    std::printf("Skipped (output exists): %llu\n", static_cast<unsigned long long>(stats.archives_existing_output));
    std::printf("Archive failures: %llu\n", static_cast<unsigned long long>(stats.archives_failed));
    std::printf("YTD resources found: %llu\n", static_cast<unsigned long long>(stats.ytd_found));
    std::printf("YTD resources changed: %llu\n", static_cast<unsigned long long>(stats.ytd_changed));
    std::printf("YTD read/parse errors: %llu\n", static_cast<unsigned long long>(stats.ytd_failed));
    std::printf("Textures resized: %llu\n", static_cast<unsigned long long>(stats.textures_resized));
    std::printf("Normal maps resized with vector filtering: %llu\n", static_cast<unsigned long long>(stats.normal_maps_resized));
    std::printf("Texture encode errors: %llu\n", static_cast<unsigned long long>(stats.textures_failed));
    std::printf("Texture data saved: %llu bytes (%.2f MiB, %.2f%%)\n",
        static_cast<unsigned long long>(texture_saved),
        static_cast<double>(texture_saved) / (1024.0 * 1024.0), texture_percent);
    std::printf("Archive bytes (rebuilt files only): %llu -> %llu\n",
        static_cast<unsigned long long>(stats.archive_bytes_before),
        static_cast<unsigned long long>(stats.archive_bytes_after));
    std::printf("[DONE] Selected-file optimization complete. Source archives were not modified.\n");
    return stats.archives_failed == 0 ? 0 : 1;
}


// HI Cleaner matches only resource filenames ending in +hi.ytd, +hidr.ytd or +hifr.ytd.
// Model suffixes such as _hi.ydr and _hi.yft are preserved.
struct HiResource {
    std::string entry_path;
    std::uint64_t resource_size = 0;
};

struct HiCleanStats {
    std::uint64_t archives_found = 0;
    std::uint64_t archives_rebuilt = 0;
    std::uint64_t archives_without_matches = 0;
    std::uint64_t archives_skipped_existing = 0;
    std::uint64_t archives_failed = 0;
    std::uint64_t resources_found = 0;
    std::uint64_t resource_bytes_found = 0;
    std::uint64_t archive_bytes_before = 0;
    std::uint64_t archive_bytes_after = 0;
};

bool is_plus_hi_ytd_name(const std::string& name) {
    const std::string lowered = lowercase_ascii(name);
    constexpr std::string_view suffixes[] = {"+hi.ytd", "+hidr.ytd", "+hifr.ytd"};
    for (const std::string_view suffix : suffixes) {
        if (lowered.size() >= suffix.size() &&
            lowered.compare(lowered.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return true;
        }
    }
    return false;
}

// Validate the structural metadata of a candidate RPF opened with an alternate
// table mode. This deliberately does NOT decode resource payloads: HI cleaning
// must preserve their stored bytes, including resources whose Deflate stream is
// not understood by ragekit.
void validate_hi_rpf_structure(const Rpf& archive) {
    const auto& entries = archive.entries();
    if (entries.empty() || !entries.front().is_directory()) {
        throw Error("candidate RPF has no root directory");
    }

    const std::uint64_t table_end = 16ull +
        static_cast<std::uint64_t>(entries.size()) * 16ull +
        archive.names_length();
    const std::uint64_t first_data_byte = ((table_end + 511ull) / 512ull) * 512ull;
    const std::uint64_t archive_size = archive.byte_size();
    std::set<std::string> seen_paths;

    for (std::size_t i = 1; i < entries.size(); ++i) {
        const RpfEntry& entry = entries[i];
        if (!is_safe_component(entry.name) || entry.path.empty()) {
            throw Error("candidate RPF contains an invalid or empty entry name at index " +
                std::to_string(i));
        }

        const std::string normalized_path = lowercase_ascii(entry.path);
        if (!seen_paths.insert(normalized_path).second) {
            throw Error("candidate RPF contains a duplicate path: " + entry.path);
        }

        if (entry.is_directory()) {
            continue;
        }

        const std::uint64_t data_length = entry.is_resource()
            ? static_cast<std::uint64_t>(entry.stored_size)
            : static_cast<std::uint64_t>(entry.stored_size != 0
                ? entry.stored_size : entry.uncompressed_size);
        const std::uint64_t data_offset =
            static_cast<std::uint64_t>(entry.offset_blocks) * 512ull;

        if (entry.is_resource() && data_length < 16ull) {
            throw Error("candidate RPF has a resource smaller than its RSC header: " + entry.path);
        }
        if (data_length != 0 && data_offset < first_data_byte) {
            throw Error("candidate RPF has file data overlapping its header: " + entry.path);
        }
        if (data_offset > archive_size || data_length > archive_size - data_offset) {
            throw Error("candidate RPF entry extends beyond the archive: " + entry.path);
        }
    }
}

struct OpenedHiChild {
    Rpf archive;
    bool used_open_fallback = false;
};

OpenedHiChild open_nested_archive_for_hi(const Rpf& parent, int entry_index) {
    const RpfEntry& entry = parent.entries().at(static_cast<std::size_t>(entry_index));
    if (!entry.is_archive()) {
        throw Error("entry is not a nested RPF archive: " + entry.path);
    }

    try {
        return OpenedHiChild{parent.open_child(entry_index), false};
    }
    catch (const std::exception& normal_error) {
        const std::string normal_message = normal_error.what();
        // A mislabeled AES archive can fail before an entry flag is decoded:
        // when its table is actually OPEN/plaintext, AES-decrypting it may make
        // entry zero stop looking like the root directory. Handle both known
        // parser signatures, then rely on the strict structural validation below.
        const bool looks_like_aes_table_mismatch =
            normal_message.find("error in RPF7 file entry") != std::string::npos ||
            normal_message.find("has no root directory") != std::string::npos;
        if (!looks_like_aes_table_mismatch) {
            throw;
        }

        // Some edited archives in mods contain nested RPFs whose header says AES,
        // while their entry/name tables are readable only as OPEN. Do not silently
        // trust that interpretation: require the RPF parser AND our structural
        // bounds/name checks to succeed before accepting it.
        Bytes child_bytes;
        try {
            child_bytes = (entry.compressed() || entry.encrypted)
                ? parent.extract(entry_index)
                : parent.extract_raw(entry_index);
        }
        catch (const std::exception& extract_error) {
            throw Error("cannot read nested archive '" + entry.path + "': normal open failed (" +
                normal_error.what() + "); stored-byte extraction failed (" + extract_error.what() + ")");
        }

        if (child_bytes.size() < 16) {
            throw Error("cannot read nested archive '" + entry.path + "': child data is too small");
        }

        std::uint32_t magic = 0;
        std::uint32_t encryption = 0;
        std::memcpy(&magic, child_bytes.data(), sizeof(magic));
        std::memcpy(&encryption, child_bytes.data() + 12, sizeof(encryption));
        if (magic != 0x52504637u || encryption != 0x0FFFFFF9u) {
            throw Error("cannot read nested archive '" + entry.path + "': normal open failed (" +
                normal_error.what() + "); safe OPEN fallback is applicable only to an RPF7 with an AES header");
        }

        // Change only the table-encryption marker in this in-memory copy. The
        // source archive remains untouched; file/resource payloads are not decoded.
        const std::uint32_t open_marker = 0x4E45504Fu;
        std::memcpy(child_bytes.data() + 12, &open_marker, sizeof(open_marker));

        try {
            Rpf fallback = Rpf::open_memory(std::move(child_bytes), entry.name);
            validate_hi_rpf_structure(fallback);
            std::fprintf(stderr,
                "[RPF FALLBACK] %s: AES table parse failed; OPEN interpretation passed structural validation (%zu entries)\n",
                entry.path.c_str(), fallback.entries().size());
            return OpenedHiChild{std::move(fallback), true};
        }
        catch (const std::exception& fallback_error) {
            throw Error("cannot read nested archive '" + entry.path + "': normal open failed (" +
                normal_error.what() + "); OPEN fallback failed validation (" + fallback_error.what() + ")");
        }
    }
}

void collect_plus_hi_ytd_recursive(
    const Rpf& archive,
    const std::string& prefix,
    std::vector<HiResource>& matches,
    unsigned depth = 0)
{
    if (depth > 32) {
        throw Error("Nested RPF depth exceeds the safety limit of 32");
    }

    const auto& entries = archive.entries();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RpfEntry& entry = entries[i];
        if (entry.is_directory()) {
            continue;
        }

        if (entry.is_archive()) {
            OpenedHiChild nested = open_nested_archive_for_hi(archive, static_cast<int>(i));
            collect_plus_hi_ytd_recursive(
                nested.archive, prefix + entry.path + "/", matches, depth + 1);
            continue;
        }

        if (entry.is_resource() && is_plus_hi_ytd_name(entry.name)) {
            matches.push_back(HiResource{
                prefix + entry.path,
                static_cast<std::uint64_t>(entry.size())
            });
        }
    }
}

bool hi_match_exists_below(
    const std::string& nested_archive_path,
    const std::set<std::string>& normalized_matches)
{
    const std::string prefix = lowercase_ascii(nested_archive_path + "/");
    const auto it = normalized_matches.lower_bound(prefix);
    return it != normalized_matches.end() &&
        it->compare(0, prefix.size(), prefix) == 0;
}

// Build only the branches that contain a matched YTD. All untouched files and
// untouched nested RPFs are copied lazily as stored bytes. This avoids opening
// or rewriting unrelated nested archives and avoids inflating YDR/YTD payloads.
RpfBuilder build_hi_clean_builder(
    const Rpf& archive,
    const std::string& prefix,
    const std::set<std::string>& normalized_matches,
    RpfEncryption output_encryption,
    bool opened_with_open_fallback = false,
    unsigned depth = 0)
{
    if (depth > 32) {
        throw Error("Nested RPF depth exceeds the safety limit while rebuilding");
    }

    if (opened_with_open_fallback) {
        for (std::size_t i = 1; i < archive.entries().size(); ++i) {
            if (archive.entries()[i].encrypted) {
                throw Error("Refusing to rebuild fallback-open archive '" + archive.name() +
                    "' because it contains individually encrypted entries; their file cipher cannot be inferred safely");
            }
        }
    }

    if (archive.encryption() != output_encryption) {
        for (std::size_t i = 1; i < archive.entries().size(); ++i) {
            if (archive.entries()[i].encrypted) {
                throw Error("Refusing to change encryption mode for nested archive '" + archive.name() +
                    "' because it contains individually encrypted entries");
            }
        }
    }

    RpfBuilder builder;
    const auto& entries = archive.entries();
    for (std::size_t i = 1; i < entries.size(); ++i) {
        const RpfEntry& entry = entries[i];
        if (entry.is_directory()) {
            builder.add_directory(entry.path);
            continue;
        }

        const std::string full_path = prefix + entry.path;
        if (entry.is_archive()) {
            if (hi_match_exists_below(full_path, normalized_matches)) {
                OpenedHiChild nested = open_nested_archive_for_hi(archive, static_cast<int>(i));
                RpfBuilder nested_builder = build_hi_clean_builder(
                    nested.archive, full_path + "/", normalized_matches,
                    output_encryption, nested.used_open_fallback, depth + 1);
                builder.add_archive(entry.path, std::move(nested_builder));
            } else {
                builder.add_stored(entry.path, archive, static_cast<int>(i));
            }
            continue;
        }

        if (entry.is_resource() && is_plus_hi_ytd_name(entry.name)) {
            if (normalized_matches.find(lowercase_ascii(full_path)) == normalized_matches.end()) {
                throw Error("HI scan/build mismatch for resource: " + full_path);
            }
            // Omit only the exact +hi.ytd, +hidr.ytd and +hifr.ytd resources.
            continue;
        }

        builder.add_stored(entry.path, archive, static_cast<int>(i));
    }

    return builder;
}

bool clean_hi_one_archive(
    const fs::path& input_archive_path,
    const fs::path& output_archive_path,
    bool dry_run,
    HiCleanStats& stats)
{
    std::printf("\n============================================================\n");
    std::printf("[RPF] %s\n", input_archive_path.string().c_str());

    if (!dry_run && fs::exists(output_archive_path)) {
        std::printf("[SKIP] Output already exists: %s\n",
            output_archive_path.string().c_str());
        ++stats.archives_skipped_existing;
        return false;
    }

    Rpf source = Rpf::open(input_archive_path.string());
    std::vector<HiResource> matches;
    collect_plus_hi_ytd_recursive(source, "", matches);
    std::sort(matches.begin(), matches.end(),
        [](const HiResource& a, const HiResource& b) {
            return a.entry_path < b.entry_path;
        });

    if (matches.empty()) {
        std::printf("[KEEP] No resources matching +hi.ytd, +hidr.ytd, or +hifr.ytd were found.\n");
        ++stats.archives_without_matches;
        return false;
    }

    std::uint64_t bytes_found = 0;
    for (const HiResource& item : matches) {
        bytes_found += item.resource_size;
        std::printf("[MATCH] %s (%llu bytes)\n",
            item.entry_path.c_str(),
            static_cast<unsigned long long>(item.resource_size));
    }

    stats.resources_found += matches.size();
    stats.resource_bytes_found += bytes_found;

    std::printf("[SCAN] Matching +hi YTD resources: %zu\n", matches.size());
    std::printf("[SCAN] Sum of extracted resource sizes: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(bytes_found),
        static_cast<double>(bytes_found) / (1024.0 * 1024.0));

    std::set<std::string> normalized_matches;
    for (const HiResource& item : matches) {
        normalized_matches.insert(lowercase_ascii(item.entry_path));
    }
    if (normalized_matches.size() != matches.size()) {
        throw Error("Duplicate matching resource paths were found; refusing to rebuild");
    }

    // Build the in-memory plan even during dry-run. This exercises the same
    // fallback/encrypted-entry safety checks without writing any output.
    RpfBuilder builder = build_hi_clean_builder(
        source, "", normalized_matches, source.encryption(), false);

    if (dry_run) {
        std::printf("[DRY-RUN] Preview and rebuild-safety checks passed. No archive was changed or written.\n");
        return true;
    }

    std::printf("[RPF] Removing matches and rebuilding only affected nested branches (%s).\n",
        rpf_encryption_name(source.encryption()));
    std::printf("[RPF] Unchanged files and nested archives will be copied as stored; resource payloads are not decoded.\n");

    const fs::path parent = output_archive_path.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent);
    }

    const fs::path temporary_path = output_archive_path.string() + ".gta5optimizer.tmp";
    if (fs::exists(temporary_path)) {
        throw Error("Temporary output already exists: " + temporary_path.string());
    }

    try {
        RpfWriteOptions options;
        options.encryption = source.encryption();
        options.name = output_archive_path.filename().string();
        builder.save(temporary_path.string(), options);

        Bytes verify_bytes = rsc::read_file(temporary_path.string());
        Rpf verify = Rpf::open_memory(std::move(verify_bytes), options.name);
        if (verify.encryption() != source.encryption()) {
            throw Error("Verification failed: output encryption differs from source");
        }

        // Re-scan the completed archive (including nested RPFs) using the same
        // guarded OPEN fallback. Publishing is allowed only when no target suffix remains.
        std::vector<HiResource> remaining_matches;
        collect_plus_hi_ytd_recursive(verify, "", remaining_matches);
        if (!remaining_matches.empty()) {
            throw Error("Verification failed: output still contains " +
                std::to_string(remaining_matches.size()) + " matching HI YTD resource(s)");
        }

        for (const HiResource& item : matches) {
            const Rpf::Location location = verify.resolve(item.entry_path);
            if (location.archive && location.entry >= 0) {
                throw Error("Verification failed: removed resource still exists: " + item.entry_path);
            }
        }

        fs::rename(temporary_path, output_archive_path);
    }
    catch (...) {
        std::error_code ignored;
        fs::remove(temporary_path, ignored);
        throw;
    }

    const std::uintmax_t input_size = fs::file_size(input_archive_path);
    const std::uintmax_t output_size = fs::file_size(output_archive_path);
    stats.archive_bytes_before += input_size;
    stats.archive_bytes_after += output_size;
    ++stats.archives_rebuilt;

    std::printf("[DONE] Rebuilt and verified: %s\n", output_archive_path.string().c_str());
    std::printf("[HI CLEANER] Resources removed: %zu\n", matches.size());
    if (input_size >= output_size) {
        const std::uintmax_t saved = input_size - output_size;
        std::printf("[RPF] %llu -> %llu bytes (saved %llu bytes, %.2f%%)\n",
            static_cast<unsigned long long>(input_size),
            static_cast<unsigned long long>(output_size),
            static_cast<unsigned long long>(saved),
            input_size ? 100.0 * static_cast<double>(saved) / static_cast<double>(input_size) : 0.0);
    } else {
        std::printf("[RPF] %llu -> %llu bytes (archive grew by %llu bytes)\n",
            static_cast<unsigned long long>(input_size),
            static_cast<unsigned long long>(output_size),
            static_cast<unsigned long long>(output_size - input_size));
    }
    std::printf("[INFO] Original archive was not modified.\n");
    return true;
}

int clean_hi_single_archive(
    const fs::path& input_archive,
    const fs::path& output_archive,
    bool dry_run)
{
    if (!fs::exists(input_archive) || !fs::is_regular_file(input_archive)) {
        throw Error("Input RPF does not exist or is not a regular file: " + input_archive.string());
    }
    if (lowercase_ascii(input_archive.extension().string()) != ".rpf") {
        throw Error("Input file must have a .rpf extension");
    }
    if (!dry_run) {
        ensure_distinct_output(input_archive, output_archive);
    }

    HiCleanStats stats;
    stats.archives_found = 1;
    std::printf("================ HI CLEANER ================\n");
    std::printf("Input: %s\n", fs::absolute(input_archive).string().c_str());
    if (dry_run) {
        std::printf("Mode: preview only (no output will be written)\n");
    } else {
        std::printf("Output: %s\n", fs::absolute(output_archive).string().c_str());
    }
    std::printf("Rule: remove only resource filenames ending exactly in +hi.ytd, +hidr.ytd, or +hifr.ytd\n");
    std::printf("Protected: _hi models and all other resources outside the three exact YTD suffixes\n");

    clean_hi_one_archive(input_archive, output_archive, dry_run, stats);
    std::printf("\n[SUMMARY] Matching resources: %llu\n",
        static_cast<unsigned long long>(stats.resources_found));
    std::printf("[SUMMARY] Extracted resource size total: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(stats.resource_bytes_found),
        static_cast<double>(stats.resource_bytes_found) / (1024.0 * 1024.0));
    if (dry_run) {
        std::printf("[DONE] Preview complete. Nothing was modified.\n");
    }
    return 0;
}

int batch_clean_hi_directory(
    const fs::path& input_directory,
    const fs::path& output_directory,
    bool dry_run)
{
    if (!fs::exists(input_directory) || !fs::is_directory(input_directory)) {
        throw Error("Input path is not an existing directory: " + input_directory.string());
    }
    if (!dry_run && !output_directory.empty()) {
        const bool same_directory = paths_are_equal(input_directory, output_directory);
        if (!same_directory &&
            (path_is_same_or_inside(output_directory, input_directory) ||
             path_is_same_or_inside(input_directory, output_directory))) {
            throw Error("Input and output directories must be separate, or exactly the same directory");
        }
    }

    std::printf("================ BATCH HI CLEANER ================\n");
    std::printf("Input: %s\n", fs::absolute(input_directory).string().c_str());
    if (dry_run) {
        std::printf("Mode: preview only (no output will be written)\n");
    } else if (output_directory.empty()) {
        std::printf("Output: beside each source archive (automatic numbered names)\n");
    } else {
        std::printf("Output: %s\n", fs::absolute(output_directory).string().c_str());
    }
    std::printf("Scan mode: recursive disk RPF search, including nested RPF contents\n");
    std::printf("Rule: remove only resource filenames ending exactly in +hi.ytd, +hidr.ytd, or +hifr.ytd\n");
    std::printf("Protected: _hi models and all other resources outside the three exact YTD suffixes\n");
    std::printf("Safety: source archives are read-only; existing outputs are never overwritten\n\n");

    const std::vector<fs::path> archives = find_rpf_files(input_directory);
    HiCleanStats stats;
    stats.archives_found = archives.size();
    std::printf("[SCAN] RPF files found on disk: %llu\n",
        static_cast<unsigned long long>(stats.archives_found));

    std::set<std::string> reserved_outputs;
    for (const fs::path& input_archive : archives) {
        std::error_code relative_ec;
        const fs::path relative = fs::relative(input_archive, input_directory, relative_ec);
        if (relative_ec || relative.empty() || relative.is_absolute()) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[FAILED] Cannot determine relative path for %s\n",
                input_archive.string().c_str());
            continue;
        }

        const fs::path desired_output = output_directory.empty()
            ? input_archive : output_directory / relative;
        try {
            const fs::path output_archive = dry_run
                ? desired_output : make_unique_output_path(desired_output, reserved_outputs);
            clean_hi_one_archive(input_archive, output_archive, dry_run, stats);
        }
        catch (const std::exception& error) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[ARCHIVE ERROR] %s: %s\n",
                input_archive.string().c_str(), error.what());
        }
    }

    std::printf("\n================ HI CLEANER SUMMARY ================\n");
    std::printf("RPF files found: %llu\n", static_cast<unsigned long long>(stats.archives_found));
    std::printf("RPF files rebuilt: %llu\n", static_cast<unsigned long long>(stats.archives_rebuilt));
    std::printf("Archives without +hi YTD: %llu\n",
        static_cast<unsigned long long>(stats.archives_without_matches));
    std::printf("Skipped (output exists): %llu\n",
        static_cast<unsigned long long>(stats.archives_skipped_existing));
    std::printf("Archive failures: %llu\n", static_cast<unsigned long long>(stats.archives_failed));
    std::printf("Matching HI YTD resources found: %llu\n",
        static_cast<unsigned long long>(stats.resources_found));
    std::printf("Sum of matching resource sizes: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(stats.resource_bytes_found),
        static_cast<double>(stats.resource_bytes_found) / (1024.0 * 1024.0));
    if (!dry_run) {
        std::printf("Archive bytes (rebuilt files only): %llu -> %llu\n",
            static_cast<unsigned long long>(stats.archive_bytes_before),
            static_cast<unsigned long long>(stats.archive_bytes_after));
    }
    std::printf("[DONE] %s. Source directory was not modified.\n",
        dry_run ? "Preview complete" : "Batch cleaning complete");
    return stats.archives_failed == 0 ? 0 : 1;
}


int batch_clean_hi_files(
    const fs::path& output_directory,
    const std::vector<fs::path>& input_files,
    bool dry_run)
{
    if (input_files.empty()) {
        throw Error("No input RPF files were provided");
    }

    std::printf("================ SELECTED-FILE HI CLEANER ================\n");
    if (dry_run) {
        std::printf("Mode: preview only (no output will be written)\n");
    } else if (output_directory.empty()) {
        std::printf("Output: beside each source archive (automatic numbered names)\n");
    } else {
        std::printf("Output: %s\n", fs::absolute(output_directory).string().c_str());
    }
    std::printf("Scan mode: selected RPF files only; nested RPF contents are scanned recursively\n");
    std::printf("Rule: remove only resource filenames ending exactly in +hi.ytd, +hidr.ytd, or +hifr.ytd\n");
    std::printf("Protected: _hi models and all other resources outside the three exact YTD suffixes\n");
    std::printf("Safety: source archives are read-only; existing outputs are never overwritten\n\n");

    HiCleanStats stats;
    stats.archives_found = input_files.size();
    std::set<std::string> reserved_outputs;

    for (const fs::path& input_archive : input_files) {
        try {
            if (!fs::exists(input_archive) || !fs::is_regular_file(input_archive)) {
                throw Error("Input is not an existing regular file: " + input_archive.string());
            }
            if (lowercase_ascii(input_archive.extension().string()) != ".rpf") {
                throw Error("Input file must have a .rpf extension: " + input_archive.string());
            }

            const fs::path desired_output = output_directory.empty()
                ? input_archive : output_directory / input_archive.filename();
            const fs::path output_archive = dry_run
                ? desired_output : make_unique_output_path(desired_output, reserved_outputs);

            clean_hi_one_archive(input_archive, output_archive, dry_run, stats);
        }
        catch (const std::exception& error) {
            ++stats.archives_failed;
            std::fprintf(stderr, "[ARCHIVE ERROR] %s: %s\n",
                input_archive.string().c_str(), error.what());
        }
    }

    std::printf("\n================ SELECTED-FILE HI CLEANER SUMMARY ================\n");
    std::printf("RPF files selected: %llu\n", static_cast<unsigned long long>(stats.archives_found));
    std::printf("RPF files rebuilt: %llu\n", static_cast<unsigned long long>(stats.archives_rebuilt));
    std::printf("Archives without +hi YTD: %llu\n",
        static_cast<unsigned long long>(stats.archives_without_matches));
    std::printf("Skipped (output exists): %llu\n",
        static_cast<unsigned long long>(stats.archives_skipped_existing));
    std::printf("Archive failures: %llu\n", static_cast<unsigned long long>(stats.archives_failed));
    std::printf("Matching HI YTD resources found: %llu\n",
        static_cast<unsigned long long>(stats.resources_found));
    std::printf("Sum of matching resource sizes: %llu bytes (%.2f MiB)\n",
        static_cast<unsigned long long>(stats.resource_bytes_found),
        static_cast<double>(stats.resource_bytes_found) / (1024.0 * 1024.0));
    if (!dry_run) {
        std::printf("Archive bytes (rebuilt files only): %llu -> %llu\n",
            static_cast<unsigned long long>(stats.archive_bytes_before),
            static_cast<unsigned long long>(stats.archive_bytes_after));
    }
    std::printf("[DONE] %s. Source archives were not modified.\n",
        dry_run ? "Preview complete" : "Selected-file cleaning complete");
    return stats.archives_failed == 0 ? 0 : 1;
}

int main(int argc, char* argv[]) {
    std::printf("=============================\n");
    std::printf("       GTA5 OPTIMIZER\n");
    std::printf("=============================\n\n");

    if (argc == 1) {
        print_usage();
        return 0;
    }

    try {
        // Backwards-compatible shorthand: one argument means list the archive.
        const bool shorthand_list = (argc == 2);
        const std::string command = shorthand_list ? "list" : argv[1];

        if (command == "list") {
            if ((!shorthand_list && argc != 3) || (shorthand_list && argc != 2)) {
                print_usage();
                return 2;
            }

            const char* archive_path = shorthand_list ? argv[1] : argv[2];
            std::printf("[RPF] Opening: %s\n\n", archive_path);
            Rpf archive = Rpf::open(archive_path);
            std::printf("[SUCCESS] Archive opened!\n");
            std::printf("Archive size: %llu bytes\n",
                static_cast<unsigned long long>(archive.byte_size()));
            std::printf("Entries: %zu\n\n", archive.entries().size());
            list_archive(archive, "");
            std::printf("\n[DONE] Archive scan completed.\n");
            return 0;
        }

        if (command == "extract") {
            if (argc != 5 && argc != 6) {
                print_usage();
                return 2;
            }
            const bool unpack_nested = (argc == 6 && std::string(argv[5]) == "--nested");
            if (argc == 6 && !unpack_nested) {
                throw Error("Unknown option: " + std::string(argv[5]));
            }

            const std::string archive_path = argv[2];
            const std::string entry_path = argv[3];
            const fs::path output_path = fs::path(argv[4]);

            std::printf("[RPF] Opening: %s\n", archive_path.c_str());
            Rpf archive = Rpf::open(archive_path);
            Rpf::Location location = archive.resolve(entry_path);

            if (!location.archive || location.entry < 0) {
                throw Error("Entry not found in archive: " + entry_path);
            }

            const RpfEntry& entry = location.archive->entries().at(
                static_cast<std::size_t>(location.entry));
            ExtractStats stats;

            if (entry.is_directory()) {
                std::printf("[EXTRACT] Directory: %s\n", entry_path.c_str());
                extract_directory(*location.archive, location.entry,
                                  output_path, unpack_nested, stats);
            } else if (entry.is_archive() && unpack_nested) {
                std::printf("[EXTRACT] Nested archive: %s\n", entry_path.c_str());
                Rpf nested = location.archive->open_child(location.entry);
                ++stats.nested_archives;
                extract_directory(nested, 0, output_path, true, stats);
            } else {
                Bytes data = entry.is_archive()
                    ? location.archive->extract_raw(location.entry)
                    : location.archive->extract(location.entry);
                write_bytes(output_path, data);
                ++stats.files;
                stats.bytes += static_cast<std::uint64_t>(data.size());
                std::printf("[OK] Extracted to: %s (%llu bytes)\n",
                    output_path.string().c_str(),
                    static_cast<unsigned long long>(data.size()));
            }

            print_extract_stats(stats);
            return 0;
        }

        if (command == "extract-all") {
            if (argc != 4 && argc != 5) {
                print_usage();
                return 2;
            }
            const bool unpack_nested = (argc == 5 && std::string(argv[4]) == "--nested");
            if (argc == 5 && !unpack_nested) {
                throw Error("Unknown option: " + std::string(argv[4]));
            }

            const std::string archive_path = argv[2];
            const fs::path output_directory = fs::path(argv[3]);

            std::printf("[RPF] Opening: %s\n", archive_path.c_str());
            Rpf archive = Rpf::open(archive_path);
            std::printf("[EXTRACT] Output: %s\n", output_directory.string().c_str());
            std::printf("[EXTRACT] Nested archives: %s\n\n",
                unpack_nested ? "unpack recursively" : "save as .rpf files");

            ExtractStats stats;
            extract_directory(archive, 0, output_directory, unpack_nested, stats);
            print_extract_stats(stats);
            return 0;
        }

        if (command == "ytd-info") {
            if (argc != 3) {
                print_usage();
                return 2;
            }
            TextureDictionary txd = load_ytd_file(argv[2]);
            print_ytd_info(txd);
            return 0;
        }

        if (command == "ytd-info-rpf") {
            if (argc != 4) {
                print_usage();
                return 2;
            }
            TextureDictionary txd = load_ytd_from_rpf(argv[2], argv[3]);
            print_ytd_info(txd);
            return 0;
        }

        if (command == "ytd-export") {
            if (argc != 4) {
                print_usage();
                return 2;
            }
            TextureDictionary txd = load_ytd_file(argv[2]);
            export_ytd(txd, argv[3]);
            return 0;
        }

        if (command == "ytd-export-rpf") {
            if (argc != 5) {
                print_usage();
                return 2;
            }
            TextureDictionary txd = load_ytd_from_rpf(argv[2], argv[3]);
            export_ytd(txd, argv[4]);
            return 0;
        }


        if (command == "ytd-optimize") {
            if (argc != 4 && argc != 5) {
                print_usage();
                return 2;
            }
            const unsigned threshold = argc == 5 ? parse_threshold(argv[4]) : 128u;
            const fs::path input_path = argv[2];
            const fs::path output_path = argv[3];
            ensure_distinct_output(input_path, output_path);

            LoadedYtd loaded = load_ytd_document(input_path.string());
            OptimizeStats stats = optimize_ytd_dictionary(loaded.dictionary, threshold);
            save_ytd_atomically(loaded.dictionary, loaded.game, output_path);
            print_optimize_stats(stats);
            std::printf("[YTD] Saved optimized dictionary: %s\n", output_path.string().c_str());
            return 0;
        }

        if (command == "ytd-optimize-rpf") {
            if (argc != 5 && argc != 6) {
                print_usage();
                return 2;
            }
            const unsigned threshold = argc == 6 ? parse_threshold(argv[5]) : 128u;
            const fs::path output_path = argv[4];
            ensure_distinct_output(fs::path(argv[2]), output_path);

            LoadedYtd loaded = load_ytd_document_from_rpf(argv[2], argv[3]);
            OptimizeStats stats = optimize_ytd_dictionary(loaded.dictionary, threshold);
            save_ytd_atomically(loaded.dictionary, loaded.game, output_path);
            print_optimize_stats(stats);
            std::printf("[YTD] Saved optimized dictionary: %s\n", output_path.string().c_str());
            std::printf("[INFO] Source RPF was not modified.\n");
            return 0;
        }

        if (command == "clean-hi") {
            if (argc != 4 && argc != 5) {
                print_usage();
                return 2;
            }
            const bool dry_run = (argc == 5 && std::string(argv[4]) == "--dry-run");
            if (argc == 5 && !dry_run) {
                throw Error("Unknown option: " + std::string(argv[4]));
            }
            return clean_hi_single_archive(
                fs::path(argv[2]), fs::path(argv[3]), dry_run);
        }

        if (command == "batch-clean-hi-files") {
            if (argc < 4) {
                print_usage();
                return 2;
            }
            const fs::path output_directory = argv[2];
            const bool dry_run = (argc >= 5 && std::string(argv[3]) == "--dry-run");
            const int first_file = dry_run ? 4 : 3;
            if (argc <= first_file) {
                throw Error("At least one input RPF file is required");
            }
            std::vector<fs::path> input_files;
            for (int i = first_file; i < argc; ++i) input_files.emplace_back(argv[i]);
            return batch_clean_hi_files(output_directory, input_files, dry_run);
        }

        if (command == "batch-clean-hi") {
            if (argc != 4 && argc != 5) {
                print_usage();
                return 2;
            }
            const bool dry_run = (argc == 5 && std::string(argv[4]) == "--dry-run");
            if (argc == 5 && !dry_run) {
                throw Error("Unknown option: " + std::string(argv[4]));
            }
            return batch_clean_hi_directory(
                fs::path(argv[2]), fs::path(argv[3]), dry_run);
        }

        if (command == "batch-optimize-files") {
            if (argc < 5) {
                print_usage();
                return 2;
            }
            const unsigned threshold = parse_threshold(argv[3]);
            std::vector<fs::path> input_files;
            for (int i = 4; i < argc; ++i) input_files.emplace_back(argv[i]);
            return batch_optimize_files(fs::path(argv[2]), input_files, threshold);
        }

        if (command == "batch-optimize") {
            if (argc != 4 && argc != 5) {
                print_usage();
                return 2;
            }
            const unsigned threshold = argc == 5 ? parse_threshold(argv[4]) : 128u;
            return batch_optimize_directory(fs::path(argv[2]), fs::path(argv[3]), threshold);
        }

        if (command == "rpf-replace-ytd") {
            if (argc != 6) {
                print_usage();
                return 2;
            }

            replace_ytd_in_rpf(
                fs::path(argv[2]),
                argv[3],
                fs::path(argv[4]),
                fs::path(argv[5]));
            return 0;
        }

        print_usage();
        return 2;
    }
    catch (const Error& error) {
        std::fprintf(stderr, "\n[GTA5 OPTIMIZER ERROR] %s\n", error.what());
        return 1;
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "\n[ERROR] %s\n", error.what());
        return 1;
    }
}
