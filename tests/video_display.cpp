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
size_t heap_caps_get_free_size(int) { return 8000000; }
void* ps_malloc(size_t n) { return malloc(n); }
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
int main(int argc,char** argv) {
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
