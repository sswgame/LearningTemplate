#!/usr/bin/env python3
"""웹 워클릿(Source/Engine/Audio/Web/WebAudioBackend.js)의 링 소비가 RingBuffer(SPSC) 위치 규칙과 같은지 node 로 돌려 본다.

규칙: 읽기 · 쓰기 위치는 늘기만 하는 uint32, 칸은 `위치 & (용량 - 1)`. C++ 생산자 쪽은 RingBufferTest.ExternalConsumerReadsByPositionMask 가 같은 규칙을 잰다.
node 는 웹 빌드(emsdk)에만 필요해 없으면 건너뛴 것으로 보고한다.
"""

from __future__ import annotations

import shutil
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.run_process import run_process  # noqa: E402

WEB_AUDIO_BACKEND_PATH = Path(__file__).resolve().parents[3] / "Source" / "Engine" / "Audio" / "Web" / "WebAudioBackend.js"

HARNESS = r"""
const fs = require('fs');
let library = null;
new Function('addToLibrary', fs.readFileSync(process.argv[1], 'utf8'))((value) => { library = value; });
let Processor = null;
const messages = [];
new Function('AudioWorkletProcessor', 'registerProcessor', library.$swWebAudio.processorSource)(
    class { constructor() { this.port = { postMessage: (text) => messages.push(text) }; } },
    (name, type) => { Processor = type; });

const capacity = 8, channelCount = 2;
const memory = new SharedArrayBuffer(4096);
const words = new Int32Array(memory), samples = new Float32Array(memory);
const readAddress = 0, writeAddress = 4, underrunAddress = 8, sampleAddress = 64;
const processor = new Processor({ processorOptions: { memory, readIndexAddress: readAddress, writeIndexAddress: writeAddress,
    sampleAddress, underrunAddress, capacity, channelCount } });

// 위치가 uint32 끝을 넘어 감기는 구간에서 시작한다.
let write = 0xFFFFFFFC;
Atomics.store(words, readAddress >> 2, write | 0);
let next = 1;
function push(count) {
    for (let i = 0; i < count; ++i) {
        samples[(sampleAddress >> 2) + ((write >>> 0) & (capacity - 1))] = next++;
        write = (write + 1) >>> 0;
    }
    Atomics.store(words, writeAddress >> 2, write | 0);
}
function pull(frames) {
    const output = [new Float32Array(frames), new Float32Array(frames)];
    processor.process([], [output]);
    return output.map((channel) => Array.from(channel));
}
function expect(label, actual, wanted) {
    if (JSON.stringify(actual) !== JSON.stringify(wanted))
        throw new Error(label + ': ' + JSON.stringify(actual) + ' != ' + JSON.stringify(wanted));
}
push(6);
expect('첫 묶음', pull(3), [[1, 3, 5], [2, 4, 6]]);
expect('읽기 위치', Atomics.load(words, readAddress >> 2) >>> 0, write);
push(8);
expect('감긴 묶음', pull(4), [[7, 9, 11, 13], [8, 10, 12, 14]]);
expect('언더런 전', words[underrunAddress >> 2], 0);
push(2);
expect('모자란 묶음', pull(4), [[15, 0, 0, 0], [16, 0, 0, 0]]);
expect('언더런 수', words[underrunAddress >> 2], 1);
expect('시작 알림', messages, ['started']);
"""


class WebAudioRingTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("node"), "node 가 PATH 에 없다")
    def test_processor_reads_ring_by_position_rule(self) -> None:
        result = run_process([shutil.which("node"), "-e", HARNESS, str(WEB_AUDIO_BACKEND_PATH)])
        self.assertEqual(0, result.return_code, result.stderr)


if __name__ == "__main__":
    unittest.main()
