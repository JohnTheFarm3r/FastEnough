#pragma once
// MCRAW container access for the player: index, compressed frames, frame metadata and audio.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace player {

struct FrameMeta {
    int width = 0, height = 0;
    int originalWidth = 0, originalHeight = 0;
    int orientation = -1;
    int iso = 0;
    double exposureNs = 0;
    bool hasBlack = false, hasWhite = false;
    std::array<float, 4> black{};
    float white = 0;
    std::array<float, 3> neutral{1, 1, 1};
    int shadingWidth = 0, shadingHeight = 0;
    std::vector<float> shading; // interleaved, four CFA positions per map point
};

// One 64 sample block of a single CFA position.
struct BlockEntry {
    uint32_t offset;  // byte offset in the compressed payload
    uint32_t format;  // bits per sample << 16 | reference value
};

// A compressed frame ready for the GPU.
struct Packet {
    int index = -1;
    std::unique_ptr<uint8_t[]> storage;
    size_t storageBytes = 0;
    const uint8_t* payload = nullptr;
    size_t payloadBytes = 0;
    std::vector<BlockEntry> blocks;
    int blocksX = 0, blocksY = 0;
    FrameMeta meta;
    size_t memoryBytes() const { return storageBytes + blocks.size() * sizeof(BlockEntry) + meta.shading.size() * sizeof(float); }
};
using PacketPtr = std::shared_ptr<const Packet>;

struct ClipInfo {
    std::string camera;
    std::string sensor = "rggb";
    int sensorOrientation = 0;
    std::array<float, 4> black{64, 64, 64, 64};
    float white = 1023;
    std::vector<float> colorMatrix1, colorMatrix2, forwardMatrix1, forwardMatrix2, calibration1, calibration2;
    std::string illuminant1, illuminant2;
    float focalLength = 0, aperture = 0;
    float baselineExposure = 0;
    int audioRate = 0, audioChannels = 0;
    bool timelapse = false;
    double fps = 30;          // playback rate
    double captureFps = 30;
    double duration = 0;      // seconds
    uint64_t fileBytes = 0;
    double averageFrameBytes = 0;
};

class Clip {
public:
    ~Clip();
    bool open(const std::wstring& path, std::string& error);

    const ClipInfo& info() const { return m_info; }
    const std::wstring& path() const { return m_path; }
    int frameCount() const { return (int)m_frames.size(); }
    double frameTime(int index) const;
    int frameAt(double seconds) const;

    // Opens an additional file handle. Each reading thread uses its own.
    void* openHandle() const;
    static void closeHandle(void* handle);
    // Reads and parses one frame. abort is polled between chunks.
    std::shared_ptr<Packet> readFrame(void* handle, int index, const std::function<bool()>& abort, std::string* error = nullptr) const;

    // Loads all audio as interleaved 16-bit PCM aligned so sample 0 matches the first frame.
    bool loadAudio(std::vector<int16_t>& pcm, const std::atomic<bool>& stop) const;

private:
    struct FrameRef { int64_t offset; int64_t timestamp; uint64_t span; };
    std::wstring m_path;
    ClipInfo m_info;
    std::vector<FrameRef> m_frames;
    std::vector<double> m_times;
    std::vector<int64_t> m_audioOffsets;
};

// Highest sample value of a frame, ignoring a few isolated hot pixels.
int measurePeak(const Packet& packet);

// Keeps compressed frames in memory and reads ahead of the playhead on worker threads.
class FrameStore {
public:
    FrameStore(std::shared_ptr<const Clip> clip, uint64_t budgetBytes);
    ~FrameStore();

    struct Playhead {
        int frame = 0;
        bool playing = false;
        bool scrubbing = false;
        bool loop = false;
        double speed = 1.0;
        bool loading = false;  // filling memory before playback starts
    };
    void setPlayhead(const Playhead& playhead);
    void request(int frame);      // frame that must be shown next
    void requestPreview(int frame); // hover preview, -1 to clear

    PacketPtr get(int frame) const;
    PacketPtr newestInRange(int first, int last) const;  // newest available frame of the range
    PacketPtr nearest(int frame, int maxDistance) const;
    void insert(std::shared_ptr<Packet> packet);

    int readyAhead(int frame, int limit) const;  // consecutive available frames
    void coverage(std::vector<uint8_t>& out) const;
    double stride() const { return m_stride.load(); }  // 1 when every frame can be read in time
    // Whether playback from here can keep every frame. Progress runs from 0 to 1.
    bool fullRateReady(float& progress) const;
    double bytesPerSecond() const { return m_rate.load(); }
    uint64_t cachedBytes() const { return m_bytes.load(); }
    bool readFailed(int frame) const;

private:
    enum State : uint8_t { Missing, Reading, Ready, Failed };
    void worker();
    int pick();                        // m_mutex held
    int distance(int frame) const;     // m_mutex held
    bool makeRoom(int candidate);      // m_mutex held
    void updateStride();               // m_mutex held

    std::shared_ptr<const Clip> m_clip;
    uint64_t m_budget;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::vector<uint8_t> m_state;
    std::vector<PacketPtr> m_packets;
    std::vector<std::thread> m_threads;
    Playhead m_playhead;
    int m_wanted = 0;
    int m_preview = -1;
    int m_reading = 0;
    int m_scrubReads = 0;
    bool m_stop = false;
    std::atomic<int> m_wantedAtomic{0};
    std::atomic<bool> m_scrubbing{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<double> m_stride{1};
    std::atomic<double> m_rate{0};
    std::atomic<uint64_t> m_bytes{0};
    double m_busySince = 0;
    double m_windowBusy = 0;
    uint64_t m_windowBytes = 0;
};

} // namespace player
