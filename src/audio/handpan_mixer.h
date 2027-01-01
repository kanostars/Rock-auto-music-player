#pragma once
#include "core/music.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace rock {
inline constexpr int audioRate=44100;
inline constexpr int sampleVariants=4;
// Each variant stores interleaved left/right samples at the original sample rate.
using SampleBank=std::array<std::array<std::vector<float>,sampleVariants>,9>;
struct AudioEvent {
    uint64_t start{}, release{}, end{};
    int target{},variant{};
    float gain{};
};
// prepare, seek and limitEnd require a stopped device. While playing, a single
// producer can publish replacement segments to the audio callback.
class HandpanMixer {
public:
    explicit HandpanMixer(SampleBank bank);
    void prepare(const Song& song,const Conversion& result,double speed=1);
    void queueSegment(const Song& song,const Conversion& segment,double speed=1);
    void seek(double seconds);
    void limitEnd(double seconds);
    void render(float* stereo,size_t frames,float volume);
    uint64_t cursor() const {return cursor_.load(std::memory_order_relaxed);}
    uint64_t endFrame() const {return endFrame_.load(std::memory_order_relaxed);}
private:
    struct Schedule {
        std::vector<AudioEvent> events;
        std::array<const AudioEvent*,128> voices{};
        size_t next{};
        uint64_t end{};
        void activate(const AudioEvent& event);
        void seek(uint64_t cursor);
    };
    void build(Schedule&,const Song&,const Conversion&,double speed);
    void mixVoices(Schedule&,float* stereo,uint64_t start,uint64_t end) const;
    SampleBank bank_;
    // Three distinct owners: callback, producer, and the atomic exchange slot.
    // Only the producer resizes/frees event vectors. Newer clicks supersede
    // any unconsumed change, even when several arrive in a single audio block.
    static constexpr unsigned ready=4;
    std::array<Schedule,3> schedules_;
    unsigned playing_{0},writing_{1};
    std::atomic<unsigned> exchange_{2};
    std::atomic<uint64_t> cursor_{},endFrame_{};
    static constexpr size_t fadeFrames=240;
    std::array<float,fadeFrames*2> tail_{};
    size_t fadeOffset_{fadeFrames};
    uint64_t fadeStart_{};
    float volume_{.6f};
};
}
