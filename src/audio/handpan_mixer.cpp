#include "handpan_mixer.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rock {
namespace {
constexpr uint64_t releaseFrames=audioRate*35/100;
uint64_t frame(double seconds) {
    if(!std::isfinite(seconds)||seconds<0||seconds>1e12)
        throw std::invalid_argument("音频时间超出支持范围。");
    return static_cast<uint64_t>(std::llround(seconds*audioRate));
}
}
HandpanMixer::HandpanMixer(SampleBank bank):bank_(std::move(bank)) {
    for(const auto& variants:bank_)for(const auto& sample:variants)
        if(sample.empty()||sample.size()%2)throw std::invalid_argument("手碟立体声采样不完整。");
}
void HandpanMixer::build(Schedule& schedule,const Song& song,const Conversion& result,double speed) {
    auto& events=schedule.events;
    events.clear();schedule.voices.fill(nullptr);schedule.next=0;
    schedule.end=frame(result.duration/speed);
    // Most MIDI files already have their strikes in order. Keep sorting and
    // merging on the producer, including the per-key sample rotation.
    std::vector<const MappedNote*> strikes;
    strikes.reserve(result.notes.size());
    for(const auto& note:result.notes)if(note.target>=0&&note.target<9)strikes.push_back(&note);
    const auto earlier=[](const MappedNote* a,const MappedNote* b){
        return a->startTick!=b->startTick?a->startTick<b->startTick:a->target<b->target;
    };
    if(!std::is_sorted(strikes.begin(),strikes.end(),earlier))std::stable_sort(strikes.begin(),strikes.end(),earlier);
    events.reserve(strikes.size());
    int previousTick=-1;
    for(const auto* note:strikes){
        const auto& source=song.notes.at(note->source);
        const auto start=frame(note->start/speed);
        const auto release=std::max(start+1,frame(note->start/speed+note->duration/speed));
        const float gain=std::clamp(source.velocity/127.f,0.f,1.f);
        // A unison across tracks has the longest duration and highest velocity
        // of the audible parts only.
        if(!events.empty()&&previousTick==note->startTick&&events.back().target==note->target){
            auto& e=events.back();
            e.release=std::max(e.release,release);e.gain=std::max(e.gain,gain);
        }else{
            events.push_back({start,release,0,note->target,0,gain});
            previousTick=note->startTick;
        }
    }
    auto byStart=[](const auto& a,const auto& b){return a.start<b.start;};
    if(!std::is_sorted(events.begin(),events.end(),byStart))std::stable_sort(events.begin(),events.end(),byStart);
    std::array<int,9> nextVariant{};
    for(auto& e:events) {
        e.variant=nextVariant[e.target]++%sampleVariants;
        e.end=std::min(e.start+bank_[e.target][e.variant].size()/2,e.release+releaseFrames);
        schedule.end=std::max(schedule.end,e.end);
    }
}
void HandpanMixer::prepare(const Song& song,const Conversion& result,double speed) {
    playing_=0;writing_=1;exchange_.store(2,std::memory_order_relaxed);
    auto& schedule=schedules_[playing_];
    build(schedule,song,result,speed);
    endFrame_.store(schedule.end,std::memory_order_relaxed);
    seek(0);
}
void HandpanMixer::queueSegment(const Song& song,const Conversion& segment,double speed) {
    auto& schedule=schedules_[writing_];
    build(schedule,song,segment,speed);
    // A bounded preview ends at the right marker, even during a release tail.
    schedule.end=frame(segment.duration/speed);
    schedule.seek(cursor());
    writing_=exchange_.exchange(writing_|ready,std::memory_order_acq_rel)&~ready;
}
void HandpanMixer::limitEnd(double seconds){
    endFrame_.store(std::min(endFrame(),frame(seconds)),std::memory_order_relaxed);
}
void HandpanMixer::Schedule::activate(const AudioEvent& event) {
    auto it=std::find(voices.begin(),voices.end(),nullptr);
    if(it==voices.end())it=std::min_element(voices.begin(),voices.end(),[](const auto* a,const auto* b){return a->end<b->end;});
    *it=&event;
}
void HandpanMixer::Schedule::seek(uint64_t cursor) {
    voices.fill(nullptr);next=0;
    while(next<events.size()&&events[next].start<cursor) {
        if(events[next].end>cursor)activate(events[next]);
        ++next;
    }
}
void HandpanMixer::seek(double seconds) {
    fadeStart_=std::min(frame(seconds),endFrame());
    cursor_.store(fadeStart_,std::memory_order_relaxed);
    fadeOffset_=fadeFrames;
    schedules_[playing_].seek(fadeStart_);
}
void HandpanMixer::mixVoices(Schedule& schedule,float* stereo,uint64_t start,uint64_t end) const {
    for(auto& voice:schedule.voices)if(voice) {
        const auto& sample=bank_[voice->target][voice->variant];
        for(uint64_t at=std::max(start,voice->start);at<std::min(end,voice->end);++at) {
            float envelope=1;
            if(at>=voice->release) {
                envelope=1-float(at-voice->release)/releaseFrames;envelope*=envelope;
            }
            for(size_t channel=0;channel<2;++channel)
                stereo[(at-start)*2+channel]+=sample[(at-voice->start)*2+channel]*voice->gain*envelope;
        }
        if(voice->end<=end)voice=nullptr;
    }
}
void HandpanMixer::render(float* stereo,size_t frames,float volume) {
    std::fill_n(stereo,frames*2,0.f);
    const auto start=cursor();
    if(fadeOffset_==fadeFrames&&(exchange_.load(std::memory_order_acquire)&ready)){
        // Capture only ringing voices before handing the old schedule back.
        // No device restart, allocations, locks or note search in the callback.
        tail_.fill(0.f);
        mixVoices(schedules_[playing_],tail_.data(),start,std::min(start+fadeFrames,endFrame()));
        playing_=exchange_.exchange(playing_,std::memory_order_acq_rel)&~ready;
        endFrame_.store(schedules_[playing_].end,std::memory_order_relaxed);
        fadeOffset_=0;
    }
    auto& schedule=schedules_[playing_];
    const auto blockEnd=std::max(start,std::min(start+frames,endFrame()));
    for(auto& voice:schedule.voices)if(voice&&voice->end<=start)voice=nullptr;
    // A block may have elapsed since the producer primed this schedule. Advance
    // to the actual render cursor, retaining the original sample offsets.
    while(schedule.next<schedule.events.size()&&schedule.events[schedule.next].start<blockEnd){
        const auto& event=schedule.events[schedule.next++];
        if(event.end>start)schedule.activate(event);
    }
    mixVoices(schedule,stereo,start,blockEnd);
    const float targetVolume=std::isfinite(volume)?std::clamp(volume,0.f,1.f):0.f;
    for(size_t i=0;i<blockEnd-start;++i) {
        volume_+=(targetVolume-volume_)*.004f;
        const float fade=std::min(1.f,float(start+i-fadeStart_)/fadeFrames);
        if(fadeOffset_<fadeFrames){
            const float blend=float(fadeOffset_)/fadeFrames;
            for(size_t ch=0;ch<2;++ch)
                stereo[i*2+ch]=std::lerp(tail_[fadeOffset_*2+ch],stereo[i*2+ch],blend);
            ++fadeOffset_;
        }
        for(size_t ch=0;ch<2;++ch)stereo[i*2+ch]=std::tanh(stereo[i*2+ch]*volume_)*fade;
    }
    cursor_.store(blockEnd,std::memory_order_relaxed);
}
}
