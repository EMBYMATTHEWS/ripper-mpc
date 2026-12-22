// Packs the tab's sound into 16-bit stereo blocks of 2048 frames (about 46 ms).
class Packer extends AudioWorkletProcessor {
  constructor() { super(); this.out = new Int16Array(4096); this.n = 0; }
  process([input]) {
    const left = input[0], right = input[1] ?? left;
    for (let i = 0; i < 128; ++i) {
      for (const ch of [left, right]) this.out[this.n++] = Math.max(-1, Math.min(1, ch ? ch[i] : 0)) * 32767;
      if (this.n === 4096) { this.port.postMessage(this.out.buffer, [this.out.buffer]); this.out = new Int16Array(4096); this.n = 0; }
    }
    return true;
  }
}
registerProcessor("packer", Packer);
