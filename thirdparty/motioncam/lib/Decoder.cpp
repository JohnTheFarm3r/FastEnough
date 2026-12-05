#include <motioncam/Decoder.hpp>
#include <motioncam/RawData.hpp>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
    #define FSEEK _fseeki64
    #define FTELL _ftelli64
#elif defined(__unix__) || defined(__linux__) || defined(__APPLE__)
    #define _FILE_OFFSET_BITS 64
    
    #define FSEEK fseeko
    #define FTELL ftello
#else
    #error Unknown platform
#endif

namespace motioncam {
    constexpr int MOTIONCAM_COMPRESSION_TYPE_LEGACY = 6;
    constexpr int MOTIONCAM_COMPRESSION_TYPE = 7;

    namespace {
        class AudioChunkLoaderImpl : public AudioChunkLoader {
            public:
                AudioChunkLoaderImpl(FILE* f, const std::vector<BufferOffset>& offsets);
                bool next(AudioChunk& output);
                
            private:
                FILE* mFile;
                const std::vector<BufferOffset>& mOffsets;
                
                size_t mIdx;
        };
    
        void read(FILE* f, void* data, size_t size, size_t items=1) {
            if(std::fread(data, size, items, f) != items) {
                throw IOException("Failed to read data");
            }
        }
    
        bool loadAudioChunk(FILE* f, const BufferOffset& o, AudioChunk& outChunk) {
            if(FSEEK(f, o.offset, SEEK_SET) != 0)
                return false;
            
            // Get audio data header
            Item audioDataItem{};
            read(f, &audioDataItem, sizeof(Item));
            
            if(audioDataItem.type != Type::AUDIO_DATA)
                throw IOException("Invalid audio data");
            
            // Read into temporary buffer
            std::vector<int16_t> tmp;

            tmp.resize((audioDataItem.size + 1) / 2);
            read(f, (void*)tmp.data(), audioDataItem.size);

            // Metadata should follow (this was added later so some files may not have it)
            Item audioMetadataItem{};
            read(f, &audioMetadataItem, sizeof(Item));
            
            Timestamp audioTimestamp = -1;
            
            if(audioMetadataItem.type == Type::AUDIO_DATA_METADATA) {
                AudioMetadata metadata;
                
                read(f, &metadata, sizeof(AudioMetadata));
                audioTimestamp = metadata.timestampNs;
            }
        
            outChunk = std::make_pair(audioTimestamp, std::move(tmp));
            
            return true;
        }

        // Unpacks an uncompressed Android camera buffer (RAW10, RAW12 or RAW16) into 16-bit pixels.
        // Returns false if the buffer is too small for the given layout.
        bool unpackUncompressed(uint16_t* dst, int width, int height,
                                const uint8_t* src, size_t srcSize,
                                const std::string& pixelFormat, size_t rowStride) {
            if(width <= 0 || height <= 0)
                return false;

            const size_t w = static_cast<size_t>(width);
            const size_t h = static_cast<size_t>(height);

            int bits = 0;
            if(pixelFormat == "raw10")
                bits = 10;
            else if(pixelFormat == "raw12")
                bits = 12;
            else if(pixelFormat == "raw16")
                bits = 16;
            else if(rowStride == 0) {
                // Unknown format name, infer the packing from the buffer size
                if(srcSize == w * h * 2)          bits = 16;
                else if(srcSize == w * h * 3 / 2) bits = 12;
                else if(srcSize == w * h * 5 / 4) bits = 10;
            }
            else {
                if(rowStride >= w * 2)            bits = 16;
                else if(rowStride >= w * 3 / 2)   bits = 12;
                else if(rowStride >= w * 5 / 4)   bits = 10;
            }

            if(bits == 0)
                return false;

            const size_t packedRow = w * static_cast<size_t>(bits) / 8;
            if(rowStride < packedRow)
                rowStride = packedRow;
            if(srcSize < rowStride * (h - 1) + packedRow)
                return false;

            for(size_t y = 0; y < h; y++) {
                const uint8_t* s = src + y * rowStride;
                uint16_t* d = dst + y * w;

                if(bits == 16) {
                    for(size_t x = 0; x < w; x++)
                        d[x] = static_cast<uint16_t>(s[x*2] | (s[x*2 + 1] << 8));
                }
                else if(bits == 12) {
                    // Two pixels in three bytes: high 8 bits of each, then both low nibbles
                    size_t x = 0;
                    for(; x + 1 < w; x += 2, s += 3) {
                        d[x]     = static_cast<uint16_t>((s[0] << 4) | (s[2] & 0x0F));
                        d[x + 1] = static_cast<uint16_t>((s[1] << 4) | (s[2] >> 4));
                    }
                    if(x < w)
                        d[x] = static_cast<uint16_t>((s[0] << 4) | (s[2] & 0x0F));
                }
                else {
                    // Four pixels in five bytes: high 8 bits of each, then the four 2-bit remainders
                    size_t x = 0;
                    for(; x + 3 < w; x += 4, s += 5) {
                        const uint8_t lo = s[4];
                        d[x]     = static_cast<uint16_t>((s[0] << 2) | (lo & 0x03));
                        d[x + 1] = static_cast<uint16_t>((s[1] << 2) | ((lo >> 2) & 0x03));
                        d[x + 2] = static_cast<uint16_t>((s[2] << 2) | ((lo >> 4) & 0x03));
                        d[x + 3] = static_cast<uint16_t>((s[3] << 2) | ((lo >> 6) & 0x03));
                    }
                    for(size_t i = 0; x < w; x++, i++)
                        d[x] = static_cast<uint16_t>((s[i] << 2) | ((s[4] >> (i * 2)) & 0x03));
                }
            }

            return true;
        }
    }
    //
    
    AudioChunkLoaderImpl::AudioChunkLoaderImpl(FILE* f, const std::vector<BufferOffset>& offsets) :
        mFile(f), mOffsets(offsets), mIdx(0) {
    }
    
    bool AudioChunkLoaderImpl::next(AudioChunk& output) {
        if(mIdx >= mOffsets.size())
            return false;
        
        if(!loadAudioChunk(mFile, mOffsets[mIdx], output)) {
            return false;
        }
        
        ++mIdx;
        return true;
    }
    
    //

    Decoder::Decoder(FILE* file) : mFile(file) {
        if(!mFile)
            throw IOException("Invalid file");
            
        init();
    }

    Decoder::Decoder(const std::string& path) : mFile(std::fopen(path.c_str(), "rb")) {
        if(!mFile)
            throw IOException("Failed to open " + path);
            
        init();
    }
    
    Decoder::~Decoder() {
        if(mFile)
            std::fclose(mFile);
    }

    void Decoder::init() {
        Header header{};
        
        // Check validity of file
        read(&header, sizeof(Header));

        // Support current version and also version 3
        if((header.version != CONTAINER_VERSION))
            throw IOException("Invalid container version");

        if(std::memcmp(header.ident, CONTAINER_ID, sizeof(CONTAINER_ID)) != 0)
            throw IOException("Invalid header id");

        // Read camera metadata
        Item metadataItem{};
        read(&metadataItem, sizeof(Item));
        
        if(metadataItem.type != Type::METADATA)
            throw IOException("Invalid camera metadata");
        
        std::vector<uint8_t> metadataJson(metadataItem.size);
        read(metadataJson.data(), metadataItem.size);
        
        // Keep the camera metadata
        auto cameraMetadataString = std::string(metadataJson.begin(), metadataJson.end());
        mMetadata = nlohmann::json::parse(cameraMetadataString);
  
        readIndex();

        reindexOffsets();

        readExtra();
        
        // Create audio loader
        mAudioLoader = std::make_unique<AudioChunkLoaderImpl>(mFile, mAudioOffsets);
    }
    
    const std::vector<Timestamp>& Decoder::getFrames() const {
        return mFrameList;
    }
    
    const nlohmann::json& Decoder::getContainerMetadata() const {
        return mMetadata;
    }
    
    int Decoder::audioSampleRateHz() const {
        return mMetadata["extraData"]["audioSampleRate"];
    }
    
    int Decoder::numAudioChannels() const {
        return mMetadata["extraData"]["audioChannels"];
    }

    uint64_t Decoder::audioSizeBytes() const {
        uint64_t bytes = 0;
        for (const auto& offset : mAudioOffsets) {
            if (FSEEK(mFile, offset.offset, SEEK_SET) != 0)
                throw IOException("Invalid audio offset");
            Item item{};
            read(&item, sizeof(item));
            if (item.type != Type::AUDIO_DATA || item.size % sizeof(int16_t) != 0)
                throw IOException("Invalid audio data");
            bytes += item.size;
        }
        return bytes;
    }
    
    void Decoder::loadAudio(std::vector<AudioChunk>& outAudioChunks) {
        for(const auto& o : mAudioOffsets) {
            AudioChunk chunk;
            
            if(!loadAudioChunk(mFile, o, chunk))
                continue;

            outAudioChunks.emplace_back(chunk);
        }
    }
    
    AudioChunkLoader& Decoder::loadAudio() const {
        return *mAudioLoader;
    }
    
    void Decoder::loadFrame(const Timestamp timestamp, std::vector<uint8_t>& outData, nlohmann::json& outMetadata) {

        if(mFrameOffsetMap.find(timestamp) == mFrameOffsetMap.end())
            throw IOException("Frame not found (timestamp: " + std::to_string(timestamp) + ")");

        int64_t offset = mFrameOffsetMap.at(timestamp).offset;

        if(FSEEK(mFile, offset, SEEK_SET) != 0)
            throw IOException("Invalid offset");

        Item bufferItem{};
        read(&bufferItem, sizeof(Item));

        if(bufferItem.type != Type::BUFFER)
            throw IOException("Invalid buffer type");

        mTmpBuffer.resize(bufferItem.size);

        read(mTmpBuffer.data(), bufferItem.size);

        // Get metadata
        Item metadataItem{};
        read(&metadataItem, sizeof(Item));

        if(metadataItem.type != Type::METADATA)
            throw IOException("Invalid metadata");

        std::vector<uint8_t> metadataJson(metadataItem.size);
        read(metadataJson.data(), metadataItem.size);

        std::string metadataString = std::string(metadataJson.begin(), metadataJson.end());
        outMetadata = nlohmann::json::parse(metadataString);

        const int width = outMetadata["width"];
        const int height = outMetadata["height"];
        const int compressionType = outMetadata.value("compressionType", 0);
        const bool isCompressed = outMetadata.value("isCompressed", compressionType != 0);

        // Decompress the buffer
        const size_t outputSizeBytes = sizeof(uint16_t) * width*height;
        outData.resize(outputSizeBytes);

        if(!isCompressed || compressionType == 0) {
            // Bracketed photo captures store the camera buffer as is
            std::string pixelFormat = outMetadata.value("pixelFormat", std::string());
            size_t rowStride = 0;
            if(outMetadata.contains("rowStride") && outMetadata["rowStride"].is_number())
                rowStride = outMetadata["rowStride"].get<size_t>();

            if(!unpackUncompressed(reinterpret_cast<uint16_t*>(outData.data()), width, height,
                                   mTmpBuffer.data(), mTmpBuffer.size(), pixelFormat, rowStride))
                throw IOException("Failed to unpack uncompressed frame");
        }
        else if(compressionType == MOTIONCAM_COMPRESSION_TYPE) {
            if(raw::Decode(reinterpret_cast<uint16_t*>(outData.data()), width, height, mTmpBuffer.data(), mTmpBuffer.size()) <= 0)
                throw IOException("Failed to uncompress frame");
        }
        else if(compressionType == MOTIONCAM_COMPRESSION_TYPE_LEGACY) {
            if(raw::DecodeLegacy(reinterpret_cast<uint16_t*>(outData.data()), width, height, mTmpBuffer.data(), mTmpBuffer.size()) <= 0)
                throw IOException("Failed to uncompress legacy frame");
        }
        else {
            throw IOException("Invalid compression type");
        }
    }

    void Decoder::loadFrameMetadata(const Timestamp timestamp, nlohmann::json& outMetadata) {
        if(mFrameOffsetMap.find(timestamp) == mFrameOffsetMap.end())
            throw IOException("Frame not found (timestamp: " + std::to_string(timestamp) + ")");
        
        int64_t offset = mFrameOffsetMap.at(timestamp).offset;

        if(FSEEK(mFile, offset, SEEK_SET) != 0)
            throw IOException("Invalid offset");

        Item bufferItem{};
        read(&bufferItem, sizeof(Item));

        if(bufferItem.type != Type::BUFFER)
            throw IOException("Invalid buffer type");

        if(FSEEK(mFile, bufferItem.size, SEEK_CUR) != 0)
            throw IOException("Failed to skip buffer data");

        // Get metadata
        Item metadataItem{};
        read(&metadataItem, sizeof(Item));
        
        if(metadataItem.type != Type::METADATA)
            throw IOException("Invalid metadata");
        
        std::vector<uint8_t> metadataJson(metadataItem.size);
        read(metadataJson.data(), metadataItem.size);
        
        std::string metadataString = std::string(metadataJson.begin(), metadataJson.end());
        outMetadata = nlohmann::json::parse(metadataString);       
    }

    void Decoder::readIndex() {
        // Seek to index item
        if(FSEEK(mFile, -static_cast<long>(sizeof(BufferIndex) + sizeof(Item)), SEEK_END) != 0)
            throw IOException("Failed to get end chunk");

        Item bufferIndexItem{};
        read(&bufferIndexItem, sizeof(Item));
        
        if(bufferIndexItem.type != Type::BUFFER_INDEX)
            throw IOException("Invalid file");
        
        BufferIndex index{};
        read(&index, sizeof(BufferIndex));
        
        // Check validity of index
        if(index.magicNumber != INDEX_MAGIC_NUMBER)
            throw IOException("Corrupted file");
        
        mOffsets.resize(index.numOffsets);
        
        // Read the index
        if(FSEEK(mFile, index.indexDataOffset, SEEK_SET) != 0) {
            throw IOException("Invalid index");
            return;
        }
        
        read(mOffsets.data(), sizeof(BufferOffset), mOffsets.size());
    }
    
    void Decoder::reindexOffsets() {
        // Sort offsets so they are in order of timestamps
        std::sort(mOffsets.begin(), mOffsets.end(), [](const auto& a, const auto&b) {
            return a.timestamp < b.timestamp;
        });
        
        mFrameList.clear();
        mFrameOffsetMap.clear();
        
        for(const auto& i : mOffsets) {
            mFrameList.push_back(i.timestamp);
            mFrameOffsetMap.insert({ i.timestamp, i });
        }
    }
    
    void Decoder::readExtra() {
        if(mOffsets.empty())
            return;
        
        auto curOffset = mOffsets[mOffsets.size() - 1].offset;

        if(FSEEK(mFile, curOffset, SEEK_SET) != 0)
            return;

        while(true) {
            Item item{};

            if(std::fread(&item, sizeof(Item), 1, mFile) != 1)
                break;
            
            // Skip things we don't need
            if(item.type == Type::BUFFER || item.type == Type::METADATA || item.type == Type::AUDIO_DATA || item.type == Type::AUDIO_DATA_METADATA) {
                if(FSEEK(mFile, item.size, SEEK_CUR) != 0)
                    break;
            }
            else if(item.type == Type::AUDIO_INDEX) {
                AudioIndex index{};
                
                read(&index, sizeof(AudioIndex));

                // Read all audio offsets
                mAudioOffsets.resize(index.numOffsets);
                
                read(mAudioOffsets.data(), sizeof(BufferOffset), mAudioOffsets.size());
            }
            else {
                break;
            }
        }
    }
    
    void Decoder::read(void* data, size_t size, size_t items) const {
        ::motioncam::read(mFile, data, size, items);
    }

} // namespace motioncam
