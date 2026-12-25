#include "../src/hdr_capture.h"
#include <cassert>

int main() {
    RECT area{-2,0,2,2}, clip{-1,0,1,2};
    uint32_t dst[]={1,2,3,4,5,6,7,8};
    uint32_t frame[]={0,0xff000000,0,0xff000000};
    assert(!snap::hdr::ApplyFrame(frame,area,clip,dst));
    for(unsigned i=0;i<8;++i) assert(dst[i]==i+1);
    static const snap::hdr::Tables lut;
    uint16_t red[]={0x3c00,0,0,0x3c00};
    frame[2]=lut.pixel(red,1.f);
    assert((frame[2]&0xff0000u) && !(frame[2]&0xffffu));
    assert(snap::hdr::ApplyFrame(frame,area,clip,dst));
    uint32_t expected[]={1,0,0xff000000,4,5,frame[2],0xff000000,8};
    for(unsigned i=0;i<8;++i) assert(dst[i]==expected[i]);
}
