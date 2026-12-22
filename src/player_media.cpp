#define NOMINMAX
#include "player_media.h"

#include <motioncam/Container.hpp>
#include <motioncam/RawData.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <windows.h>

namespace player {
namespace {

using nlohmann::json;
using motioncam::Item;
using motioncam::Type;

constexpr int kBlock = 64;
constexpr size_t kPayloadStart = 16;
constexpr uint32_t kBlockBytes[17] = {0, 8, 16, 24, 32, 40, 48, 64, 64, 80, 80, 128, 128, 128, 128, 128, 128};

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool readAt(HANDLE file, uint64_t offset, void* data, size_t bytes, const std::function<bool()>& abort = {}) {
    auto* out = static_cast<uint8_t*>(data);
    while (bytes > 0) {
        if (abort && abort()) return false;
        const DWORD part = (DWORD)std::min<size_t>(bytes, 4u << 20);
        OVERLAPPED at{};
        at.Offset = (DWORD)offset;
        at.OffsetHigh = (DWORD)(offset >> 32);
        DWORD got = 0;
        if (!ReadFile(file, out, part, &got, &at) || got == 0) return false;
        out += got;
        offset += got;
        bytes -= got;
    }
    return true;
}

double number(const json& object, const char* key, double fallback) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<double>() : fallback;
}

std::vector<float> floats(const json& object, const char* key) {
    std::vector<float> out;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_array()) return out;
    for (const auto& value : *it) {
        if (!value.is_number()) return {};
        out.push_back(value.get<float>());
    }
    return out;
}

std::string text(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

uint32_t u32(const uint8_t* p) {
    uint32_t value;
    std::memcpy(&value, p, 4);
    return value;
}

// Unpacks one 64 sample block. Samples are stored as eight interleaved lanes.
void unpackBlock(uint16_t* out, int bits, const uint8_t* p) {
    auto row = [&](int group, auto&& value) {
        for (int lane = 0; lane < 8; ++lane) out[group * 8 + lane] = (uint16_t)value(lane);
    };
    const uint8_t* b[10];
    for (int i = 0; i < 10; ++i) b[i] = p + i * 8;
    switch (bits) {
    case 0: std::memset(out, 0, kBlock * 2); break;
    case 1: for (int g = 0; g < 8; ++g) row(g, [&](int l) { return (b[0][l] >> g) & 1; }); break;
    case 2: for (int g = 0; g < 8; ++g) row(g, [&](int l) { return (b[g >> 2][l] >> ((g & 3) * 2)) & 3; }); break;
    case 3:
        row(0, [&](int l) { return b[0][l] & 7; });
        row(1, [&](int l) { return (b[0][l] >> 3) & 7; });
        row(2, [&](int l) { return (b[0][l] >> 6) | (((b[2][l] >> 6) & 1) << 2); });
        row(3, [&](int l) { return b[1][l] & 7; });
        row(4, [&](int l) { return (b[1][l] >> 3) & 7; });
        row(5, [&](int l) { return (b[1][l] >> 6) | (((b[2][l] >> 7) & 1) << 2); });
        row(6, [&](int l) { return b[2][l] & 7; });
        row(7, [&](int l) { return (b[2][l] >> 3) & 7; });
        break;
    case 4: for (int g = 0; g < 8; ++g) row(g, [&](int l) { return (b[g >> 1][l] >> ((g & 1) * 4)) & 15; }); break;
    case 5:
        for (int g = 0; g < 5; ++g) row(g, [&](int l) { return b[g][l] & 31; });
        row(5, [&](int l) { return (b[0][l] >> 5) | (((b[3][l] >> 5) & 3) << 3); });
        row(6, [&](int l) { return (b[1][l] >> 5) | (((b[4][l] >> 5) & 3) << 3); });
        row(7, [&](int l) { return (b[2][l] >> 5) | ((b[3][l] >> 7) << 3) | ((b[4][l] >> 7) << 4); });
        break;
    case 6:
        for (int g = 0; g < 6; ++g) row(g, [&](int l) { return b[g][l] & 63; });
        row(6, [&](int l) { return (b[0][l] >> 6) | ((b[1][l] >> 6) << 2) | ((b[2][l] >> 6) << 4); });
        row(7, [&](int l) { return (b[3][l] >> 6) | ((b[4][l] >> 6) << 2) | ((b[5][l] >> 6) << 4); });
        break;
    case 7: case 8: for (int g = 0; g < 8; ++g) row(g, [&](int l) { return b[g][l]; }); break;
    case 9: case 10:
        for (int g = 0; g < 4; ++g) row(g, [&](int l) { return b[g][l] | (((b[4][l] >> (g * 2)) & 3) << 8); });
        for (int g = 0; g < 4; ++g) row(g + 4, [&](int l) { return b[g + 5][l] | (((b[9][l] >> (g * 2)) & 3) << 8); });
        break;
    default: std::memcpy(out, p, kBlock * 2); break;
    }
}

// Side tables (bits and references) use the same block coding with a two byte header.
bool decodeTable(const uint8_t* data, size_t size, size_t offset, size_t expected, std::vector<uint16_t>& out) {
    if (offset + 4 > size) return false;
    const size_t count = u32(data + offset);
    offset += 4;
    if (count < expected || count > expected + kBlock * 4) return false;
    out.resize((count + kBlock - 1) / kBlock * kBlock);
    for (size_t i = 0; i < count; i += kBlock) {
        if (offset + 2 > size) return false;
        const int bits = data[offset] >> 4;
        const uint16_t reference = (uint16_t)(((data[offset] & 15) << 8) | data[offset + 1]);
        offset += 2;
        if (offset + kBlockBytes[bits] > size) return false;
        unpackBlock(&out[i], bits, data + offset);
        offset += kBlockBytes[bits];
        for (int k = 0; k < kBlock; ++k) out[i + k] = (uint16_t)(out[i + k] + reference);
    }
    return true;
}

bool buildBlocks(Packet& packet) {
    const uint8_t* data = packet.payload;
    const size_t size = packet.payloadBytes;
    if (size < kPayloadStart) return false;
    const uint32_t width = u32(data), height = u32(data + 4);
    if (width == 0 || height == 0 || width > 32768 || height > 32768 || width % kBlock || (int)width < packet.meta.width) return false;
    packet.blocksX = (int)(width / kBlock);
    packet.blocksY = (int)((height + 3) / 4);
    if (packet.blocksY * 4 < packet.meta.height) return false;
    const size_t count = (size_t)packet.blocksX * packet.blocksY * 4;
    thread_local std::vector<uint16_t> bits, references;
    if (!decodeTable(data, size, u32(data + 8), count, bits)) return false;
    if (!decodeTable(data, size, u32(data + 12), count, references)) return false;
    packet.blocks.resize(count);
    size_t offset = kPayloadStart;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t depth = std::min<uint32_t>(bits[i], 16);
        const uint32_t bytes = kBlockBytes[depth];
        if (offset + bytes > size) {
            // Damaged tail: show it black instead of reading past the end.
            packet.blocks[i] = {0, 0};
            continue;
        }
        packet.blocks[i] = {(uint32_t)offset, depth << 16 | references[i]};
        offset += bytes;
    }
    return true;
}

// Stores plain 16-bit pixels in the block layout so every frame takes the same GPU path.
void blocksFromPixels(Packet& packet, const std::vector<uint16_t>& pixels) {
    const int width = packet.meta.width, height = packet.meta.height;
    packet.blocksX = (width + kBlock - 1) / kBlock;
    packet.blocksY = (height + 3) / 4;
    const size_t count = (size_t)packet.blocksX * packet.blocksY * 4;
    packet.storageBytes = count * kBlock * 2;
    packet.storage = std::make_unique<uint8_t[]>(packet.storageBytes);
    packet.payload = packet.storage.get();
    packet.payloadBytes = packet.storageBytes;
    packet.blocks.resize(count);
    auto* out = reinterpret_cast<uint16_t*>(packet.storage.get());
    for (size_t i = 0; i < count; ++i) {
        packet.blocks[i] = {(uint32_t)(i * kBlock * 2), 16u << 16};
        const int bx = (int)(i / 4 % packet.blocksX), by = (int)(i / 4 / packet.blocksX), c = (int)(i & 3);
        for (int k = 0; k < kBlock; ++k) {
            const int x = std::min(bx * kBlock + (k & 31) * 2 + (c & 1), width - 1);
            const int y = std::min(by * 4 + (k >> 5) * 2 + (c >> 1), height - 1);
            out[i * kBlock + k] = pixels[(size_t)y * width + x];
        }
    }
}

bool unpackCameraBuffer(const Packet& packet, const std::string& format, size_t stride, std::vector<uint16_t>& pixels) {
    const size_t w = packet.meta.width, h = packet.meta.height;
    int bits = format == "raw10" ? 10 : format == "raw12" ? 12 : format == "raw16" ? 16 : 0;
    if (!bits) {
        const size_t row = stride ? stride : packet.payloadBytes / std::max<size_t>(h, 1);
        bits = row >= w * 2 ? 16 : row >= w * 3 / 2 ? 12 : row >= w * 5 / 4 ? 10 : 0;
    }
    if (!bits || !w || !h) return false;
    const size_t packed = w * bits / 8;
    stride = std::max(stride, packed);
    if (packet.payloadBytes < stride * (h - 1) + packed) return false;
    pixels.assign(w * h, 0);
    for (size_t y = 0; y < h; ++y) {
        const uint8_t* s = packet.payload + y * stride;
        uint16_t* d = pixels.data() + y * w;
        if (bits == 16) std::memcpy(d, s, w * 2);
        else if (bits == 12)
            for (size_t x = 0; x + 1 < w; x += 2, s += 3) {
                d[x] = (uint16_t)(s[0] << 4 | (s[2] & 15));
                d[x + 1] = (uint16_t)(s[1] << 4 | s[2] >> 4);
            }
        else
            for (size_t x = 0; x + 3 < w; x += 4, s += 5)
                for (int i = 0; i < 4; ++i) d[x + i] = (uint16_t)(s[i] << 2 | ((s[4] >> (i * 2)) & 3));
    }
    return true;
}

void parseFrameMeta(const json& j, FrameMeta& m) {
    m.width = (int)number(j, "width", 0);
    m.height = (int)number(j, "height", 0);
    m.originalWidth = (int)number(j, "originalWidth", m.width);
    m.originalHeight = (int)number(j, "originalHeight", m.height);
    m.orientation = (int)number(j, "orientation", -1);
    m.iso = (int)number(j, "iso", 0);
    m.exposureNs = number(j, "exposureTime", 0);
    const auto black = floats(j, "dynamicBlackLevel");
    if (black.size() >= 4) {
        std::copy_n(black.begin(), 4, m.black.begin());
        m.hasBlack = true;
    }
    m.white = (float)number(j, "dynamicWhiteLevel", 0);
    m.hasWhite = m.white > 0;
    const auto neutral = floats(j, "asShotNeutral");
    if (neutral.size() >= 3 && neutral[0] > 0 && neutral[1] > 0 && neutral[2] > 0) std::copy_n(neutral.begin(), 3, m.neutral.begin());
    const int sw = (int)number(j, "lensShadingMapWidth", 0), sh = (int)number(j, "lensShadingMapHeight", 0);
    const auto map = j.find("lensShadingMap");
    if (sw > 1 && sh > 1 && sw <= 256 && sh <= 256 && map != j.end() && map->is_array() && map->size() >= 4) {
        const size_t points = (size_t)sw * sh;
        std::vector<float> gains(points * 4, 1.0f);
        bool valid = true;
        for (int c = 0; c < 4 && valid; ++c) {
            const auto& plane = (*map)[c];
            if (!plane.is_array() || plane.size() < points) { valid = false; break; }
            for (size_t i = 0; i < points; ++i) {
                const float gain = plane[i].is_number() ? plane[i].get<float>() : 1.0f;
                gains[i * 4 + c] = std::isfinite(gain) && gain > 0 ? std::min(gain, 16.0f) : 1.0f;
            }
        }
        if (valid) {
            m.shading = std::move(gains);
            m.shadingWidth = sw;
            m.shadingHeight = sh;
        }
    }
}

} // namespace

Clip::~Clip() = default;

void* Clip::openHandle() const {
    HANDLE file = CreateFileW(m_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return file == INVALID_HANDLE_VALUE ? nullptr : file;
}

void Clip::closeHandle(void* handle) {
    if (handle) CloseHandle((HANDLE)handle);
}

bool Clip::open(const std::wstring& path, std::string& error) {
    m_path = path;
    HANDLE file = (HANDLE)openHandle();
    if (!file) { error = "The file could not be opened."; return false; }
    struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closer{file};
    try {
        LARGE_INTEGER size{};
        GetFileSizeEx(file, &size);
        m_info.fileBytes = (uint64_t)size.QuadPart;

        motioncam::Header header{};
        Item item{};
        if (!readAt(file, 0, &header, sizeof(header)) || std::memcmp(header.ident, motioncam::CONTAINER_ID, sizeof(header.ident)) != 0) {
            error = "This is not a MotionCam RAW file.";
            return false;
        }
        if (header.version != motioncam::CONTAINER_VERSION) { error = "This MCRAW version is not supported."; return false; }
        if (!readAt(file, sizeof(header), &item, sizeof(item)) || item.type != Type::METADATA || item.size > (64u << 20)) {
            error = "The camera information is damaged.";
            return false;
        }
        std::vector<char> metadata(item.size);
        if (!readAt(file, sizeof(header) + sizeof(item), metadata.data(), metadata.size())) { error = "The camera information is damaged."; return false; }
        const json j = json::parse(metadata.begin(), metadata.end());

        struct { Item item; motioncam::BufferIndex index; } tail{};
        const uint64_t tailOffset = m_info.fileBytes - sizeof(Item) - sizeof(motioncam::BufferIndex);
        if (m_info.fileBytes < 64 || !readAt(file, tailOffset, &tail.item, sizeof(Item)) ||
            !readAt(file, tailOffset + sizeof(Item), &tail.index, sizeof(tail.index)) ||
            tail.item.type != Type::BUFFER_INDEX || tail.index.magicNumber != (int32_t)motioncam::INDEX_MAGIC_NUMBER ||
            tail.index.numOffsets <= 0 || tail.index.numOffsets > 50'000'000) {
            error = "The recording is incomplete. Its frame index is missing.";
            return false;
        }
        std::vector<motioncam::BufferOffset> offsets(tail.index.numOffsets);
        if (!readAt(file, tail.index.indexDataOffset, offsets.data(), offsets.size() * sizeof(offsets[0]))) { error = "The frame index is damaged."; return false; }

        // The next frame in the file bounds how much has to be read for the current one.
        std::sort(offsets.begin(), offsets.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
        for (size_t i = 0; i < offsets.size(); ++i) {
            const uint64_t span = i + 1 < offsets.size() ? (uint64_t)(offsets[i + 1].offset - offsets[i].offset) : 0;
            m_frames.push_back({offsets[i].offset, offsets[i].timestamp, span});
        }
        const int64_t lastFrame = offsets.back().offset;
        std::sort(m_frames.begin(), m_frames.end(), [](const auto& a, const auto& b) { return a.timestamp < b.timestamp; });

        // The audio index follows the last frame.
        for (uint64_t at = (uint64_t)lastFrame; readAt(file, at, &item, sizeof(item));) {
            at += sizeof(item);
            if (item.type == Type::AUDIO_INDEX) {
                motioncam::AudioIndex index{};
                if (readAt(file, at, &index, sizeof(index)) && index.numOffsets > 0 && index.numOffsets < 50'000'000) {
                    std::vector<motioncam::BufferOffset> audio((size_t)index.numOffsets);
                    if (readAt(file, at + sizeof(index), audio.data(), audio.size() * sizeof(audio[0])))
                        for (const auto& a : audio) m_audioOffsets.push_back(a.offset);
                }
                break;
            }
            if (item.type != Type::BUFFER && item.type != Type::METADATA && item.type != Type::AUDIO_DATA && item.type != Type::AUDIO_DATA_METADATA) break;
            at += item.size;
        }

        const auto black = floats(j, "blackLevel");
        for (size_t i = 0; i < 4 && i < black.size(); ++i) m_info.black[i] = black[i];
        m_info.white = (float)number(j, "whiteLevel", 1023);
        m_info.sensor = text(j, "sensorArrangment");
        if (m_info.sensor.empty()) m_info.sensor = text(j, "sensorArrangement");
        m_info.sensorOrientation = (int)number(j, "sensorOrientation", 0);
        m_info.colorMatrix1 = floats(j, "colorMatrix1");
        m_info.colorMatrix2 = floats(j, "colorMatrix2");
        m_info.forwardMatrix1 = floats(j, "forwardMatrix1");
        m_info.forwardMatrix2 = floats(j, "forwardMatrix2");
        m_info.calibration1 = floats(j, "calibrationMatrix1");
        m_info.calibration2 = floats(j, "calibrationMatrix2");
        m_info.illuminant1 = text(j, "colorIlluminant1");
        m_info.illuminant2 = text(j, "colorIlluminant2");
        m_info.baselineExposure = (float)number(j, "baselineExposure", 0);
        const auto focal = floats(j, "focalLengths"), aperture = floats(j, "apertures");
        if (!focal.empty()) m_info.focalLength = focal[0];
        if (!aperture.empty()) m_info.aperture = aperture[0];
        if (const auto extra = j.find("extraData"); extra != j.end() && extra->is_object()) {
            m_info.audioRate = (int)number(*extra, "audioSampleRate", 0);
            m_info.audioChannels = (int)number(*extra, "audioChannels", 0);
            if (const auto post = extra->find("postProcessSettings"); post != extra->end() && post->is_object())
                if (const auto build = post->find("metadata"); build != post->end() && build->is_object()) {
                    m_info.camera = text(*build, "build.manufacturer");
                    const std::string model = text(*build, "build.model");
                    if (!model.empty()) m_info.camera += (m_info.camera.empty() ? "" : " ") + model;
                }
        }
        if (m_info.camera.empty()) m_info.camera = text(j, "uniqueCameraModel");
    } catch (const std::exception&) {
        error = "The camera information is damaged.";
        return false;
    }

    const int count = frameCount();
    double median = 1.0 / 30.0;
    if (count > 1) {
        std::vector<int64_t> steps;
        for (int i = 1; i < count; ++i) steps.push_back(m_frames[i].timestamp - m_frames[i - 1].timestamp);
        std::nth_element(steps.begin(), steps.begin() + steps.size() / 2, steps.end());
        median = std::max(1e-4, steps[steps.size() / 2] / 1e9);
    }
    m_info.captureFps = 1.0 / median;
    // Timelapse clips play at a normal rate instead of the capture interval.
    m_info.timelapse = m_info.captureFps < 1.0;
    m_info.fps = m_info.timelapse ? 30.0 : m_info.captureFps;
    m_times.resize(count);
    for (int i = 0; i < count; ++i)
        m_times[i] = m_info.timelapse ? i / 30.0 : (m_frames[i].timestamp - m_frames[0].timestamp) / 1e9;
    m_info.duration = m_times.back() + 1.0 / m_info.fps;
    m_info.averageFrameBytes = (double)m_info.fileBytes / count;
    return true;
}

double Clip::frameTime(int index) const {
    return m_times.empty() ? 0 : m_times[std::clamp(index, 0, frameCount() - 1)];
}

int Clip::frameAt(double seconds) const {
    const auto it = std::upper_bound(m_times.begin(), m_times.end(), seconds + 1e-6);
    return std::clamp((int)(it - m_times.begin()) - 1, 0, std::max(0, frameCount() - 1));
}

std::shared_ptr<Packet> Clip::readFrame(void* handle, int index, const std::function<bool()>& abort, std::string* error) const {
    if (!handle || index < 0 || index >= frameCount()) return nullptr;
    const FrameRef& frame = m_frames[index];
    HANDLE file = (HANDLE)handle;
    auto fail = [&](const char* message) -> std::shared_ptr<Packet> {
        if (error) *error = message;
        return nullptr;
    };

    auto packet = std::make_shared<Packet>();
    packet->index = index;
    Item buffer{};
    uint64_t span = frame.span;
    if (span < 32 || span > (512u << 20)) {
        Item meta{};
        if (!readAt(file, frame.offset, &buffer, sizeof(buffer)) || buffer.type != Type::BUFFER) return fail("The frame is damaged.");
        if (!readAt(file, frame.offset + sizeof(Item) + buffer.size, &meta, sizeof(meta)) || meta.type != Type::METADATA) return fail("The frame is damaged.");
        span = 2 * sizeof(Item) + (uint64_t)buffer.size + meta.size;
        if (span > (512u << 20)) return fail("The frame is damaged.");
    }
    packet->storage = std::make_unique_for_overwrite<uint8_t[]>((size_t)span);
    packet->storageBytes = (size_t)span;
    if (!readAt(file, frame.offset, packet->storage.get(), (size_t)span, abort)) return fail("The frame could not be read.");
    std::memcpy(&buffer, packet->storage.get(), sizeof(buffer));
    Item meta{};
    if (buffer.type != Type::BUFFER || 2 * sizeof(Item) + (uint64_t)buffer.size > span) return fail("The frame is damaged.");
    const uint8_t* metaStart = packet->storage.get() + sizeof(Item) + buffer.size;
    std::memcpy(&meta, metaStart, sizeof(meta));
    if (meta.type != Type::METADATA || 2 * sizeof(Item) + (uint64_t)buffer.size + meta.size > span) return fail("The frame is damaged.");
    packet->payload = packet->storage.get() + sizeof(Item);
    packet->payloadBytes = buffer.size;

    try {
        const char* text = reinterpret_cast<const char*>(metaStart + sizeof(Item));
        const json j = json::parse(text, text + meta.size);
        parseFrameMeta(j, packet->meta);
        const int w = packet->meta.width, h = packet->meta.height;
        if (w < 16 || h < 16 || w > 32768 || h > 32768) return fail("The frame size is not supported.");
        const int compression = (int)number(j, "compressionType", 0);
        const bool compressed = j.value("isCompressed", compression != 0) && compression != 0;
        if (compressed && compression == 7) {
            if (!buildBlocks(*packet)) return fail("The frame data is damaged.");
        } else if (compressed && compression == 6) {
            std::vector<uint16_t> pixels((size_t)w * h);
            if (packet->payloadBytes < 8 || !motioncam::raw::DecodeLegacy(pixels.data(), w, h, packet->payload, packet->payloadBytes)) return fail("The frame data is damaged.");
            blocksFromPixels(*packet, pixels);
        } else if (!compressed) {
            std::vector<uint16_t> pixels;
            const auto format = j.find("pixelFormat");
            if (!unpackCameraBuffer(*packet, format != j.end() && format->is_string() ? format->get<std::string>() : "", (size_t)number(j, "rowStride", 0), pixels))
                return fail("The pixel format is not supported.");
            blocksFromPixels(*packet, pixels);
        } else {
            return fail("The compression type is not supported.");
        }
    } catch (const std::exception&) {
        return fail("The frame information is damaged.");
    }
    return packet;
}

bool Clip::loadAudio(std::vector<int16_t>& pcm, const std::atomic<bool>& stop) const {
    pcm.clear();
    const int channels = m_info.audioChannels, rate = m_info.audioRate;
    if (m_info.timelapse || m_audioOffsets.empty() || rate < 8000 || rate > 192000 || channels < 1 || channels > 2) return false;
    HANDLE file = (HANDLE)openHandle();
    if (!file) return false;
    struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closer{file};
    std::vector<double> starts;
    std::vector<uint8_t> chunk;
    for (const int64_t offset : m_audioOffsets) {
        if (stop) return false;
        Item item{};
        if (!readAt(file, offset, &item, sizeof(item)) || item.type != Type::AUDIO_DATA || item.size > (16u << 20)) continue;
        // Samples are followed by an item holding the time the chunk was received.
        struct { Item item; int64_t timestamp; } stamp{};
        chunk.resize(item.size + sizeof(Item) + 8);
        if (!readAt(file, offset + sizeof(Item), chunk.data(), chunk.size())) {
            chunk.resize(item.size);
            if (!readAt(file, offset + sizeof(Item), chunk.data(), chunk.size())) continue;
        } else {
            std::memcpy(&stamp.item, chunk.data() + item.size, sizeof(Item));
            std::memcpy(&stamp.timestamp, chunk.data() + item.size + sizeof(Item), 8);
        }
        const size_t samples = item.size / 2 / channels * channels;
        const size_t old = pcm.size();
        pcm.resize(old + samples);
        std::memcpy(pcm.data() + old, chunk.data(), samples * 2);
        if (stamp.item.type == Type::AUDIO_DATA_METADATA && stamp.timestamp > 0)
            starts.push_back((stamp.timestamp - m_frames[0].timestamp) / 1e9 - (double)pcm.size() / channels / rate);
    }
    if (pcm.empty()) return false;
    if (!starts.empty()) {
        // Chunks carry their arrival time, so the median gives a stable start of the recording.
        std::nth_element(starts.begin(), starts.begin() + starts.size() / 2, starts.end());
        const double start = starts[starts.size() / 2];
        if (std::abs(start) < 5.0) {
            const size_t shift = (size_t)std::llround(std::abs(start) * rate) * channels;
            if (start > 0) pcm.insert(pcm.begin(), shift, 0);
            else pcm.erase(pcm.begin(), pcm.begin() + std::min(shift, pcm.size()));
        }
    }
    return !pcm.empty();
}

int measurePeak(const Packet& packet) {
    std::vector<uint32_t> histogram(65536);
    uint16_t samples[kBlock];
    // Every third block group is enough to find the clipping point.
    for (size_t i = 0; i < packet.blocks.size(); i += (i & 3) == 3 ? 9 : 1) {
        const BlockEntry& block = packet.blocks[i];
        unpackBlock(samples, (int)(block.format >> 16), packet.payload + block.offset);
        for (uint16_t s : samples) ++histogram[(uint16_t)(s + (block.format & 0xFFFF))];
    }
    uint32_t above = 0;
    for (int value = 65535; value > 0; --value) {
        above += histogram[value];
        if (above >= 24) return value;
    }
    return 0;
}

// Frame store

FrameStore::FrameStore(std::shared_ptr<const Clip> clip, uint64_t budgetBytes)
    : m_clip(std::move(clip)), m_budget(budgetBytes), m_state(m_clip->frameCount(), Missing), m_packets(m_clip->frameCount()) {
    const int threads = std::clamp((int)std::thread::hardware_concurrency() / 2, 2, 6);
    for (int i = 0; i < threads; ++i) m_threads.emplace_back([this] { worker(); });
}

FrameStore::~FrameStore() {
    m_stopping = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    for (auto& thread : m_threads) thread.join();
}

void FrameStore::setPlayhead(const Playhead& playhead) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const bool moved = playhead.frame != m_playhead.frame || playhead.playing != m_playhead.playing ||
                       playhead.scrubbing != m_playhead.scrubbing || playhead.loop != m_playhead.loop;
    m_playhead = playhead;
    m_scrubbing = playhead.scrubbing;
    updateStride();
    if (moved) m_wake.notify_all();
}

void FrameStore::request(int frame) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_wanted == frame) return;
    m_wanted = frame;
    m_wantedAtomic = frame;
    m_wake.notify_all();
}

void FrameStore::requestPreview(int frame) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_preview == frame) return;
    m_preview = frame;
    if (frame >= 0) m_wake.notify_one();
}

PacketPtr FrameStore::get(int frame) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return frame >= 0 && frame < (int)m_packets.size() ? m_packets[frame] : nullptr;
}

PacketPtr FrameStore::newestInRange(int first, int last) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    last = std::min(last, (int)m_packets.size() - 1);
    for (int i = last; i >= std::max(first, 0); --i)
        if (m_packets[i]) return m_packets[i];
    return nullptr;
}

PacketPtr FrameStore::nearest(int frame, int maxDistance) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int count = (int)m_packets.size();
    for (int d = 0; d <= maxDistance; ++d) {
        if (frame - d >= 0 && frame - d < count && m_packets[frame - d]) return m_packets[frame - d];
        if (frame + d < count && frame + d >= 0 && m_packets[frame + d]) return m_packets[frame + d];
    }
    return nullptr;
}

void FrameStore::insert(std::shared_ptr<Packet> packet) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int index = packet->index;
    if (index < 0 || index >= (int)m_packets.size() || m_packets[index]) return;
    m_bytes += packet->memoryBytes();
    m_packets[index] = std::move(packet);
    m_state[index] = Ready;
}

int FrameStore::readyAhead(int frame, int limit) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    int ready = 0;
    while (ready < limit && frame + ready < (int)m_packets.size() && m_state[frame + ready] >= Ready) ++ready;
    return ready;
}

void FrameStore::coverage(std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    out.resize(m_state.size());
    for (size_t i = 0; i < m_state.size(); ++i) out[i] = m_state[i] == Ready;
}

bool FrameStore::readFailed(int frame) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return frame >= 0 && frame < (int)m_state.size() && m_state[frame] == Failed;
}

int FrameStore::distance(int frame) const {
    const int count = (int)m_state.size();
    const int ahead = frame - m_playhead.frame;
    if (ahead >= 0) return ahead;
    return m_playhead.loop ? ahead + count : count - ahead;
}

bool FrameStore::makeRoom(int candidate) {
    const uint64_t need = (uint64_t)(m_clip->info().averageFrameBytes * 1.15) * (m_reading + 1);
    while (m_bytes + need > m_budget) {
        int victim = -1, farthest = candidate >= 0 ? distance(candidate) : -1;
        for (int i = 0; i < (int)m_state.size(); ++i) {
            if (m_state[i] != Ready || i == m_wanted) continue;
            const int d = distance(i);
            if (d > farthest) { farthest = d; victim = i; }
        }
        if (victim < 0) return false;
        m_bytes -= m_packets[victim]->memoryBytes();
        m_packets[victim].reset();
        m_state[victim] = Missing;
    }
    return true;
}

int FrameStore::pick() {
    const int count = (int)m_state.size();
    auto missing = [&](int i) { return i >= 0 && i < count && m_state[i] == Missing; };
    // Two scrub reads at a time, so the newest position is always next in line.
    if (m_playhead.scrubbing && m_scrubReads >= 2) return -1;
    if (missing(m_wanted)) { makeRoom(m_wanted); return m_wanted; }
    if (missing(m_preview)) { makeRoom(m_preview); return m_preview; }
    if (m_playhead.scrubbing) return missing(m_playhead.frame) && makeRoom(m_playhead.frame) ? m_playhead.frame : -1;

    const int here = m_playhead.frame;
    const double step = std::max(1.0, m_stride.load());
    const int horizon = std::max(12, (int)(m_clip->info().fps * m_playhead.speed * 2.0));
    auto wrap = [&](int i) { return i < count ? i : m_playhead.loop ? i % count : -1; };
    // Frames needed soon come first. For a slow drive they are thinned out evenly.
    for (double slot = std::floor(here / step) + 1; slot * step <= here + horizon; ++slot) {
        const int frame = wrap((int)(slot * step));
        if (missing(frame)) return makeRoom(frame) ? frame : -1;
    }
    // With time to spare, spread frames over the whole clip so scrubbing always has one close by.
    const bool spare = m_rate > m_clip->info().fps * m_playhead.speed * m_clip->info().averageFrameBytes;
    if (spare || !(m_playhead.playing || m_playhead.loading)) {
        for (int spacing : {32, 16, 8})
            for (int i = 0; i < count; i += spacing)
                if (missing(i) && !(m_playhead.playing && i < here)) return makeRoom(i) ? i : -1;
    }
    // Then fill the remaining clip, skipping frames that would arrive too late.
    const int skip = step > 1.0 ? (int)(m_clip->info().fps * m_playhead.speed * 0.6) : 0;
    for (int k = 1 + skip; k < count; ++k) {
        const int frame = wrap(here + k);
        if (missing(frame)) return makeRoom(frame) ? frame : -1;
    }
    return -1;
}

bool FrameStore::fullRateReady(float& progress) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const ClipInfo& info = m_clip->info();
    const int count = (int)m_state.size();
    int missing = 0;
    for (int i = m_playhead.frame; i < count; ++i) missing += m_state[i] == Missing || m_state[i] == Reading;
    progress = 1;
    if (missing == 0) return true;
    const double playTime = (count - m_playhead.frame) / (info.fps * m_playhead.speed), rate = m_rate;
    // The rest may still be read during playback, with a margin for a drive that slows down.
    const double allowed = playTime * rate * 0.85 / info.averageFrameBytes;
    const double total = count - m_playhead.frame;
    progress = (float)std::clamp((total - missing) / std::max(1.0, total - allowed), 0.0, 1.0);
    return (rate > 0 && missing <= allowed) || m_bytes > m_budget * 0.93;
}

void FrameStore::updateStride() {
    if (!m_playhead.playing) { m_stride = 1; return; }
    const ClipInfo& info = m_clip->info();
    const double perSecond = info.fps * m_playhead.speed;
    const double needed = perSecond * info.averageFrameBytes;
    const double rate = m_rate;
    if (rate <= 0 || needed <= rate) { m_stride = 1; return; }
    const int count = (int)m_state.size();
    int ready = 0, missing = 0;
    bool contiguous = true;
    for (int i = m_playhead.frame + 1; i < count; ++i) {
        if (m_state[i] == Missing) { contiguous = false; ++missing; }
        else if (contiguous) ++ready;
    }
    if (missing == 0) { m_stride = 1; return; }
    // Full rate is fine when the buffer lasts until everything ahead has been read.
    const double buffered = ready / perSecond;
    const double remaining = missing * info.averageFrameBytes / rate;
    const double playTime = (count - m_playhead.frame) / perSecond;
    if (remaining < playTime) { m_stride = 1; return; }
    if (m_stride == 1 && buffered > 0.35) return;
    // Quarter steps keep the cadence stable while the measured speed varies a little.
    m_stride = std::clamp(std::ceil(needed / (rate * 0.94) * 4) / 4, 1.25, 30.0);
}

void FrameStore::worker() {
    void* handle = m_clip->openHandle();
    std::unique_lock<std::mutex> lock(m_mutex);
    while (!m_stop) {
        const int frame = handle ? pick() : -1;
        if (frame < 0) {
            m_wake.wait_for(lock, std::chrono::milliseconds(250));
            continue;
        }
        m_state[frame] = Reading;
        const bool scrubRead = m_playhead.scrubbing;
        m_scrubReads += scrubRead;
        if (m_reading++ == 0) m_busySince = nowSeconds();
        lock.unlock();
        // Scrubbing drops reads made for playback. Its own reads finish, so the picture keeps moving.
        bool aborted = false;
        auto packet = m_clip->readFrame(handle, frame, [&] {
            aborted = m_stopping || (m_scrubbing && !scrubRead && m_wantedAtomic != frame);
            return aborted;
        });
        lock.lock();
        const double now = nowSeconds();
        if (packet) {
            m_windowBytes += packet->storageBytes;
            m_bytes += packet->memoryBytes();
            m_packets[frame] = std::move(packet);
            m_state[frame] = Ready;
        } else {
            m_state[frame] = aborted ? Missing : Failed;
        }
        m_windowBusy += now - m_busySince;
        m_busySince = now;
        --m_reading;
        m_scrubReads -= scrubRead;
        if (m_windowBusy > 0.4) {
            const double rate = m_windowBytes / m_windowBusy;
            m_rate = m_rate <= 0 ? rate : m_rate * 0.6 + rate * 0.4;
            m_windowBusy = 0;
            m_windowBytes = 0;
        }
        updateStride();
    }
    lock.unlock();
    Clip::closeHandle(handle);
}

} // namespace player
