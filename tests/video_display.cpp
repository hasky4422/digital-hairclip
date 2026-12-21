#ifdef NDEBUG
#undef NDEBUG  // These tests use assert even in optimized desktop builds.
#endif
// Desktop verification of the same RGB565 damage masks, bands and cache
// as the firmware. Build with C++17 and run with paths to .m1v or .dhc files.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <vector>
#include <cassert>
#define PL_MPEG_IMPLEMENTATION
#include "../firmware/src/pl_mpeg.h"
constexpr unsigned DisplayWidth=320, DisplayHeight=170;
constexpr int MALLOC_CAP_SPIRAM=0;
bool radio=false, batteryLogging=false;
unsigned presetCpuMHz=0;
constexpr unsigned MaxMediaFrames=900;
size_t available=8000000, largest=8000000, allocationLimit=8000000;
size_t heap_caps_get_free_size(int) { return available; }
size_t heap_caps_get_largest_free_block(int) { return largest; }
void* ps_malloc(size_t n) { return n<=allocationLimit ? malloc(n) : nullptr; }
unsigned getCpuFrequencyMhz() { return 160; }
unsigned micros() { return 0; }

using Image = std::vector<uint16_t>;
Image framebuffer(54400), panel(54400), expected(54400);
uint16_t* decodedFrame=framebuffer.data();
void presentMotionFrame() { panel=framebuffer; }
void convertVideoFrame(const plm_frame_t&,const uint32_t* dirty,unsigned first,unsigned end) {
    for (unsigned y=first;y<end;y++)
        for (unsigned x=0;x<320;x++)
            if (dirty[y/16]&(1u<<(x/16))) framebuffer[y*320+x]=expected[y*320+x];
}
#include "../firmware/src/motion.h"

bool queueBand(const Band& b,unsigned slot) {
    assert(b.x+b.w<=320 && b.y+b.h<=170 && b.w && b.h && b.h<=32 && slot<=1);
    for (unsigned y=b.y;y<b.y+b.h;y++)
        std::copy_n(decodedFrame+y*320+b.x,b.w,panel.data()+y*320+b.x);
    return true;
}
bool finishBand() { return true; }
static void reference(const plm_frame_t& f) {
    auto sat=[](int v){return std::clamp(v>>8,0,255);};
    for(int y=0;y<170;y++) for(int x=0;x<320;x++) {
        int i=(y>>1)*f.cb.width+(x>>1);
        int cb=f.cb.data[i]-128,cr=f.cr.data[i]-128;
        int l=298*(f.y.data[y*f.y.width+x]-16)+128;
        expected[y*320+x]=((sat(l+409*cr)>>3)<<11) |
            ((sat(l-100*cb-208*cr)>>2)<<5) | (sat(l+516*cb)>>3);
    }
}
// A file cursor may move only to an independent frame/block boundary.
struct Animation {
    size_t pos, length;
    size_t position() const { return pos; }
    size_t size() const { return length; }
    bool seek(size_t offset) { pos=offset; return offset<=length; }
};

static void jpegAnimation(unsigned frames,unsigned block,bool limited) {
    loopCache.beginAnimation();
    Animation file{0,frames};
    for (unsigned pass=0;pass<3;++pass) {
        unsigned cached=0;
        for (unsigned i=0;i<frames;++i) {
            const bool replay=loopCache.ready;
            Damage d;
            uint16_t period=0;
            if (!replay) {
                assert(file.pos==i);
                ++file.pos;
                period=100+i;
                d.full();
                std::fill(framebuffer.begin(),framebuffer.end(),i+1);
            } else ++cached;
            loopCache.exchange(d,period);
            assert(period==100+i && d.rows[10]==AllColumns);
            assert(std::all_of(framebuffer.begin(),framebuffer.end(),[i](auto v){return v==i+1;}));
            assert(loopCache.advanceAnimation(file,0,replay,file.pos%block==0));
            assert(loopCache.used<=loopCache.capacity && loopCache.capacity<=available-LoopCache::Reserve);
        }
        assert(limited==loopCache.partial);
        if (pass) {
            assert(cached>0 && cached%block==0);
            assert(limited ? cached<frames : cached==frames);
        }
    }
}

static void rectangles(unsigned frames, bool limited) {
    struct Rect { uint32_t bytes; uint16_t duration,delta,x,y,w,h; };
    loopCache.beginAnimation();
    Animation file{0,frames};
    Image canvas(54400),wanted(54400);
    for (unsigned pass=0;pass<3;++pass) {
        for (unsigned i=0;i<frames;++i) {
            const bool replay=loopCache.ready;
            Rect rect{};
            const unsigned width=i%2 ? 13 : 320;
            if (!replay) {
                assert(file.pos++==i);
                rect={0,uint16_t(100+i),uint16_t(i%2),uint16_t(320-width),0,uint16_t(width),170};
                std::fill_n(decodedFrame,width*170,i+1);
            }
            assert(loopCache.rectangle(rect));
            assert(rect.w==width && rect.h==170 && rect.x==320-width && rect.duration==100+i);
            for (unsigned y=0;y<170;++y) for (unsigned x=0;x<width;++x) {
                unsigned j=320*y+320-width+x;
                auto v=decodedFrame[y*width+x];
                canvas[j]=rect.delta ? canvas[j]^v : v;
                wanted[j]=i%2 ? wanted[j]^(i+1) : i+1;
            }
            assert(canvas==wanted);
            assert(loopCache.advanceAnimation(file,0,replay,true));
            std::fill(framebuffer.begin(),framebuffer.end(),0xffff);
        }
    }
    assert(loopCache.partial==limited);
    loopCache.clear();
}

static void timing() {
    // Two outliers, including the first picture after a rewind.
    for (int pass=0;pass<3;pass++) {
        for (unsigned i=0;i<50;i++) {
            const bool heavy=i==0 || i==31;
            assert(playbackClock()==(pass && heavy ? 240u : 160u));
            replayTiming.record(heavy && !pass);
        }
        if (pass) assert(playbackClock()==240);
        replayTiming.rewind();
    }
    assert(playbackClock(false)==160);
    ReplayTiming cold;
    for (unsigned pass=0;pass<3;++pass) {
        for (unsigned i=0;i<20;++i) {
            assert(cold.boost()==((pass && i==11) || (pass==2 && i==2)));
            cold.record(i==11 || (pass==1 && i==2) || (pass==2 && i==7));
        }
        cold.rewind();
    }
    assert(cold.marked==2);
    presetCpuMHz=80;
    assert(playbackClock()==80);
    presetCpuMHz=0;
    loopCache.ready=true;
    assert(playbackClock()==160);
    loopCache.clear();
    replayTiming={};
    for (unsigned i=0;i<50;i++) replayTiming.record(true);
    replayTiming.rewind();
    assert(playbackClock()==160); // Leave sustained load to the moving average.
    replayTiming={};
    for (unsigned i=0;i<=MaxMediaFrames;i++) replayTiming.record(i==0);
    replayTiming.rewind();
    assert(!replayTiming.length && !replayTiming.marked && playbackClock()==160);
}

int main(int argc,char** argv) {
    timing();
    available=LoopCache::Reserve;
    loopCache.beginAnimation();
    assert(!loopCache.bytes);
    available=8000000;
    largest=LoopCache::Limit;
    jpegAnimation(12,1,false);
    jpegAnimation(40,1,true);
    jpegAnimation(40,5,true);
    rectangles(6,false);
    rectangles(80,true);
    largest=available;
    jpegAnimation(40,5,false);
    rectangles(80,false);
    allocationLimit=LoopCache::Limit;
    jpegAnimation(40,5,true);
    assert(loopCache.capacity && loopCache.capacity<=allocationLimit);
    allocationLimit=available;
    loopCache.begin(100000);
    assert(loopCache.capacity==LoopCache::Limit);
    radio=true;
    loopCache.beginAnimation();
    assert(!loopCache.bytes);
    radio=false;
    puts("Verified complete and partial GIF loops, block boundaries and XOR rectangles");
    assert(argc>1);
    for(int i=1;i<argc;i++) {
        FILE* file=fopen(argv[i],"rb");
        assert(file);
        fseek(file,0,SEEK_END);
        std::vector<uint8_t> bytes(ftell(file));
        rewind(file);
        assert(fread(bytes.data(),1,bytes.size(),file)==bytes.size());
        fclose(file);
        uint32_t offset=0;
        if (!memcmp(bytes.data(),"DHM1",4)) {
            memcpy(&offset,bytes.data()+4,4);
            offset+=8;
        }
        auto* v=plm_video_create_with_buffer(plm_buffer_create_with_memory(
            bytes.data()+offset,bytes.size()-offset,0),1);
        plm_video_set_no_delay(v,1);
        loopCache.begin(bytes.size()-offset);
        forceRedraw=true;
        unsigned count=0, cached=0;
        for (int pass=0;pass<2;pass++) {
            unsigned n=0;
            while(auto* f=plm_video_decode(v)) {
                assert(f->width==320 && f->height==170);
                reference(*f);
                Damage damage;
                uint16_t period=33;
                if (loopCache.ready) {
                    loopCache.exchange(damage,period);
                    cached++;
                } else {
                    auto* skip=plm_video_unchanged(v);
                    for(unsigned row=0;row<11;row++) damage.rows[row]=AllColumns&~skip[row];
                    if (!n) damage.full();
                }
                if (pass && n%71==36) {
                    std::fill(panel.begin(),panel.end(),0);
                    forceRedraw=true;
                }
                uint32_t elapsed=0;
                displayChanges(damage,loopCache.ready?nullptr:f,elapsed);
                if (!loopCache.ready) loopCache.exchange(damage,period);
                assert(panel==expected && framebuffer==expected && period==33);
                n++;
            }
            assert(n && (!pass || count==n));
            count=n;
            if (!pass) loopCache.finish();
            plm_video_rewind(v);
        }
        plm_video_destroy(v);
        printf("%s: %u frames verified twice, %u cached\n",argv[i],count,cached);
    }
}
