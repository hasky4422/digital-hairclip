// Offline MPEG-1 encoder for the 320x170 display. Reuse the preview decoder
// for the VLC codebooks and for closed-loop prediction (no reference drift).
const HairClipMpeg = (() => {
  'use strict';
  const M = JSMpeg.Decoder.MPEG1Video;
  function codes(tree) {
    const table = [];
    function walk(i, bits, length) {
      if (i < 0) return;
      if (!tree[i]) { table[tree[i+2]] = (length << 16) | bits; return; }
      walk(tree[i], bits*2, length+1);
      walk(tree[i+1], bits*2+1, length+1);
    }
    walk(0,0,0);
    return table;
  }
  const dcY = codes(M.DCT_DC_SIZE_LUMINANCE), dcC = codes(M.DCT_DC_SIZE_CHROMINANCE);
  const coeff = codes(M.DCT_COEFF), pattern = codes(M.CODE_BLOCK_PATTERN);
  const increment = codes(M.MACROBLOCK_ADDRESS_INCREMENT), motion = codes(M.MOTION);
  const zig = M.ZIG_ZAG, matrix = M.DEFAULT_INTRA_QUANT_MATRIX;
  const basis = Float32Array.from({length:64}, (_,i) => {
    const u = i >> 3, x = i & 7;
    return (u ? .5 : Math.SQRT1_2/2) * Math.cos((2*x+1)*u*Math.PI/16);
  });

  class Bits {
    constructor() { this.data = new Uint8Array(256*1024); this.reset(); }
    reset() { this.size = this.bits = this.pending = 0; }
    put(value,n) {
      this.pending = (this.pending << n) | (value & ((1<<n)-1));
      this.bits += n;
      while (this.bits >= 8) {
        if (this.size === this.data.length) throw new RangeError('Слишком сложный кадр');
        this.bits -= 8;
        this.data[this.size++] = this.pending >>> this.bits;
      }
    }
    code(c) {
      if (!c) throw new Error('Ошибка таблицы MPEG');
      this.put(c & 65535, c >>> 16);
    }
    align() { if (this.bits) this.put(0,8-this.bits); }
    start(code) { this.align(); this.put(0,16); this.put(256+code,16); }
  }

  // Separable forward DCT. Each pass transposes its result.
  function transform(input,out) {
    for (let i=0;i<64;i+=8) {
      for (let j=0;j<64;j+=8) {
        out[j+(i>>3)] = input[i]*basis[j] + input[i+1]*basis[j+1] +
          input[i+2]*basis[j+2] + input[i+3]*basis[j+3] +
          input[i+4]*basis[j+4] + input[i+5]*basis[j+5] +
          input[i+6]*basis[j+6] + input[i+7]*basis[j+7];
      }
    }
  }
  return class Encoder {
    constructor(gop=120, trimResiduals=false) {
      this.trimResiduals=trimResiduals;
      this.gop=gop;
      this.decoder = new M({videoBufferSize:256*1024,decodeFirstFrame:false,streaming:true});
      this.out = new Bits();
      this.y = new Uint8Array(320*176);
      this.cb = new Uint8Array(160*88);
      this.cr = new Uint8Array(160*88);
      this.a = new Float32Array(64);
      this.b = new Float32Array(64);
      this.blocks = Array.from({length:6},()=>new Int16Array(64));
      this.dc = [128,128,128];
    }

    convert(rgba) {
      for (let y=0;y<176;y+=2) {
        const top = Math.min(y,168)*320;
        for (let x=0;x<320;x+=2) {
          let r=0,g=0,b=0;
          for (let j=0;j<4;j++) {
            const d = x+(j&1)+(j>>1)*320;
            const i = (y>=170 ? 169*320+x+(j&1) : top+d)*4;
            const R=rgba[i], G=rgba[i+1], B=rgba[i+2];
            this.y[y*320+d] = 16+((66*R+129*G+25*B+128)>>8);
            r+=R; g+=G; b+=B;
          }
          const k = y*80+(x>>1);
          this.cb[k]=128+((-38*r-74*g+112*b+512)>>10);
          this.cr[k]=128+((112*r-94*g-18*b+512)>>10);
        }
      }
    }

    // Motion vectors use half-pixels. Refine the integer search with the
    // same rounded interpolation as the on-device MPEG decoder.
    predict(x,y,q) {
      const ref=this.decoder.forwardY, src=this.y;
      let best=Infinity, dx=0,dy=0;
      const test=(u,v)=>{
        if (2*x+u<0 || 2*y+v<0 || 2*x+u>608 || 2*y+v>320 ||
            u < -16 || v < -16 || u > 15 || v > 15) return;
        const delta=(u>>1)+(v>>1)*320, h=u&1, t=v&1;
        let score=(u||v) ? 9*q+Math.abs(u)+Math.abs(v) : 0;
        for (let j=0;j<16 && score<best;j+=2) {
          const p=(y+j)*320+x;
          // Stagger samples so vertical details on odd columns count too.
          for (let i=p+((j>>1)&1);i<p+16;i+=2) {
            const k=i+delta;
            const pred=h && t ? (ref[k]+ref[k+1]+ref[k+320]+ref[k+321]+2)>>2 :
              h ? (ref[k]+ref[k+1]+1)>>1 : t ? (ref[k]+ref[k+320]+1)>>1 : ref[k];
            score+=Math.abs(src[i]-pred);
          }
        }
        if (score<best) { best=score; dx=u; dy=v; }
      };
      test(0,0);
      if (best>q*32) {
        for (const step of [8,4,2,1]) {
          const a=dx,b=dy;
          for (let u=-step;u<=step;u+=step)
            for (let v=-step;v<=step;v+=step) if (u||v) test(a+u,b+v);
        }
      }
      this.dx=dx; this.dy=dy;
      return best;
    }

    block(index,src,ref,p,stride,intra,q) {
      const block=this.blocks[index], a=this.a;
      const u=index>=4 ? (this.dx/2)|0 : this.dx, v=index>=4 ? (this.dy/2)|0 : this.dy;
      let r=p+(v>>1)*stride+(u>>1);
      const h=u&1, t=v&1;
      let error=0;
      for (let j=0;j<64;j+=8,p+=stride,r+=stride) for (let i=0;i<8;i++) {
        let pred=0;
        if (!intra) {
          const k=r+i;
          pred=h && t ? (ref[k]+ref[k+1]+ref[k+stride]+ref[k+stride+1]+2)>>2 :
            h ? (ref[k]+ref[k+1]+1)>>1 : t ? (ref[k]+ref[k+stride]+1)>>1 : ref[k];
        }
        const z=src[p+i]-pred;
        a[j+i]=z; error+=z*z;
      }
      if (!intra && error<q*q*3) return false;
      transform(a,this.b); transform(this.b,a);
      if (intra) block[0]=Math.round(a[0]/8);
      // Spend more bits on low-contrast residuals in the coarser modes.
      const lambda=q===1 ? (this.trimResiduals ? 3 : 1) : q===2 ? 1.24 : q===3 ? .64 : .56;
      let any=false, run=0;
      for (let i=intra?1:0;i<64;i++) {
        const j=zig[i], abs=Math.abs(a[j]);
        let value=0;
        if (intra) value=Math.min(255,Math.floor(abs*8/(q*matrix[j])+.45));
        else if (abs>q) {
          // Score both nearby levels against skipping, using decoder
          // oddification and the bits needed for the actual zero run.
          const first=Math.min(255,Math.max(1,Math.floor((abs+(1-(q&1)))/(2*q))));
          let cost=abs*abs;
          for (let l=first;l>0 && l>=first-1;l--) {
            const key=(run<<8)|l, vlc=coeff[key];
            const bits=vlc ? (vlc>>>16)+1+(key===1 && i?1:0) : l>127?28:20;
            const diff=abs-((2*l+1)*q-(1-(q&1)));
            const score=diff*diff+lambda*q*q*bits;
            if (score<cost) { value=l; cost=score; }
          }
          this.gain+=abs*abs-cost;
        }
        block[i]=a[j]<0 ? -value : value;
        if (value) { any=true; run=0; } else run++;
      }
      return intra || any;
    }

    emit(index,intra) {
      const block=this.blocks[index], w=this.out;
      if (intra) {
        const channel=index<4?0:index-3;
        const d=block[0]-this.dc[channel];
        this.dc[channel]=block[0];
        const n=32-Math.clz32(Math.abs(d));
        w.code((channel?dcC:dcY)[n]);
        if (n) w.put(d<0?d-1:d,n);
      }
      let run=0;
      for (let i=intra?1:0;i<64;i++) {
        const value=block[i];
        if (!value) { run++; continue; }
        const key=(run<<8)|Math.abs(value);
        if (coeff[key]) {
          w.code(coeff[key]);
          if (key===1 && i) w.put(1,1);
          w.put(value<0?1:0,1);
        } else {
          w.code(coeff[65535]); w.put(run,6);
          if (Math.abs(value)>127) w.put(value<0?128:0,8);
          w.put(value,8);
        }
        run=0;
      }
      w.put(2,2);
    }

    frame(rgba,number,q) {
      const w=this.out, ref=this.decoder, key=number%this.gop===0;
      // Spend some of the saved periodic keyframe bytes on the initial reference.
      if (key && q>2) q--;
      this.convert(rgba);
      w.reset();
      if (key) {
        w.start(0xb3); w.put(320,12); w.put(170,12); w.put(1,4); w.put(5,4);
        w.put(0x3ffff,18); w.put(1,1); w.put(112,10); w.put(0,3);
        w.start(0xb8); w.put(Math.floor(number/1800),10); w.put(1,1); w.put(Math.floor(number/30)%60,6);
        w.put(0,6); w.put(1,1); w.put(0,1);
      }
      w.start(0); w.put(number%this.gop,10); w.put(key?1:2,3); w.put(65535,16);
      if (!key) w.put(1,4);
      w.put(0,1);
      // One slice per picture. Long runs of unchanged blocks need escapes.
      w.start(1); w.put(q,5); w.put(0,1);
      let skip=0,px=0,py=0;
      this.dc.fill(128);
      for (let y=0;y<176;y+=16) {
        for (let x=0;x<320;x+=16) {
          const intra=key || this.predict(x,y,q)>2000;
          if (intra) this.dx=this.dy=0;
          this.gain=0;
          let cbp=0;
          for (let i=0;i<4;i++) {
            const p=(y+((i>>1)*8))*320+x+(i&1)*8;
            if (this.block(i,this.y,ref.forwardY,p,320,intra,q)) cbp|=32>>i;
          }
          const c=y*80+(x>>1);
          if (this.block(4,this.cb,ref.forwardCb,c,160,intra,q)) cbp|=2;
          if (this.block(5,this.cr,ref.forwardCr,c,160,intra,q)) cbp|=1;
          // A zero-motion update costs a macroblock header and a panel
          // refresh. Keep small residuals in the prediction error until
          // their combined benefit pays for updating the 16x16 block.
          if (!intra && !this.dx && !this.dy && this.gain<(q===1 ? (this.trimResiduals ? 150 : 24) : q===2 ? 80 : q===3 ? 90 : 120)) cbp=0;
          if (!intra && !cbp && !this.dx && !this.dy && (x||y) && (x<304||y<160)) {
            this.dc.fill(128); px=py=0; skip++; continue;
          }
          while (skip>=33) { w.code(increment[35]); skip-=33; }
          w.code(increment[skip+1]); skip=0;
          if (intra) {
            if (key) w.put(1,1); else w.put(3,5);
            px=py=0;
          } else {
            this.dc.fill(128);
            if (cbp && !this.dx && !this.dy) {
              w.put(1,2); px=py=0;
            } else {
              w.put(1,cbp?1:3);
              w.code(motion[((this.dx-px+16)&31)-16]);
              w.code(motion[((this.dy-py+16)&31)-16]);
              px=this.dx; py=this.dy;
            }
            if (cbp) w.code(pattern[cbp]);
          }
          for (let i=0;i<6;i++) if (cbp&(32>>i)) this.emit(i,intra);
        }
      }
      w.align();
      const bytes=w.data.slice(0,w.size);
      ref.bits.index=ref.bits.byteLength=0;
      ref.write(0,bytes);
      if (!ref.decode()) throw new Error('Не удалось проверить кадр MPEG');
      return bytes;
    }
  };
})();
