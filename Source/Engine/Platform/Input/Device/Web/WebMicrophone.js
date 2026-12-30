/**
 * @file WebMicrophone.js
 * @brief 마이크 입력의 브라우저 쪽(Emscripten JS 라이브러리) — C++ 쪽은 Engine/Platform/Input/Device/Web/WebMicrophoneBackend.cpp.
 * @details getUserMedia 는 보안 문맥(HTTPS · localhost)에서만 있고 권한 대화가 비동기다. 거절 · 실패하면 표본이 없는 입력으로 남는다.
 *          컨텍스트는 장치 기본 샘플레이트로 열고 워클릿이 요청한 레이트로 내린다(다른 레이트의 스트림 연결을 거절하는 브라우저가 있다).
 *          모든 함수는 메인(브라우저) 스레드에서 돈다(`__proxy: 'sync'`). 표본은 메모리에만 두고 닫을 때 버린다.
 *          출처: https://developer.mozilla.org/en-US/docs/Web/API/MediaDevices/getUserMedia
 */
addToLibrary({
    $swMicrophone: {
        nextID: 1,
        mapStream: {},
        processorURL: null,
        // 구간 평균으로 레이트를 내린다(입력 레이트 >= 목표 레이트). 출력에는 쓰지 않는다(무음).
        processorSource: `
class SwCaptureProcessor extends AudioWorkletProcessor {
    constructor(options) {
        super();
        this.step = sampleRate / options.processorOptions.targetRate;
        this.boundary = this.step;
        this.position = 0;
        this.sum = 0;
        this.count = 0;
    }
    process(inputs) {
        const channel = inputs[0][0];
        if (!channel) return true;
        const listSample = [];
        for (const sample of channel) {
            this.sum += sample;
            this.count += 1;
            this.position += 1;
            if (this.position >= this.boundary) {
                listSample.push(this.sum / this.count);
                this.sum = 0;
                this.count = 0;
                this.boundary += this.step;
            }
        }
        if (listSample.length > 0) this.port.postMessage(listSample);
        return true;
    }
}
registerProcessor('sw-capture', SwCaptureProcessor);
`,
    },

    swMicrophoneStart__proxy: 'sync',
    swMicrophoneStart__deps: ['$swMicrophone'],
    swMicrophoneStart: (targetRate) => {
        if (!navigator.mediaDevices || typeof AudioContext === 'undefined' || typeof AudioWorkletNode === 'undefined') return 0;
        let context;
        try {
            context = new AudioContext();
        } catch (error) {
            console.warn('[Microphone] AudioContext could not be created: ' + error);
            return 0;
        }
        const id = swMicrophone.nextID++;
        const stream = { context: context, media: null, node: null, listSample: [], bStopped: false };
        swMicrophone.mapStream[id] = stream;
        if (swMicrophone.processorURL === null) swMicrophone.processorURL = URL.createObjectURL(new Blob([swMicrophone.processorSource], { type: 'text/javascript' }));
        navigator.mediaDevices
            .getUserMedia({ audio: { channelCount: 1, echoCancellation: true, noiseSuppression: true }, video: false })
            .then((media) => {
                // 허락이 닫은 뒤에 왔으면 바로 끈다(녹음 표시가 남지 않게)
                if (stream.bStopped) {
                    for (const track of media.getTracks()) track.stop();
                    return;
                }
                stream.media = media;
                return context.audioWorklet.addModule(swMicrophone.processorURL).then(() => {
                    if (stream.bStopped) return;
                    const node = new AudioWorkletNode(context, 'sw-capture', { numberOfInputs: 1, numberOfOutputs: 1, processorOptions: { targetRate: targetRate } });
                    node.port.onmessage = (event) => {
                        for (const sample of event.data) stream.listSample.push(sample);
                        // 읽는 쪽이 멈춰도 1 초보다 쌓지 않는다
                        if (stream.listSample.length > targetRate) stream.listSample.splice(0, stream.listSample.length - targetRate);
                    };
                    context.createMediaStreamSource(media).connect(node);
                    node.connect(context.destination);
                    stream.node = node;
                    return context.resume();
                });
            })
            .catch((error) => console.warn('[Microphone] unavailable: ' + error.name + ' ' + error.message));
        return id;
    },

    swMicrophoneRead__proxy: 'sync',
    swMicrophoneRead__deps: ['$swMicrophone'],
    swMicrophoneRead: (id, pSample, capacity) => {
        const stream = swMicrophone.mapStream[id];
        if (!stream) return 0;
        const listSample = stream.listSample.splice(0, capacity);
        for (let index = 0; index < listSample.length; ++index) {
            HEAP16[(pSample >> 1) + index] = Math.max(-32768, Math.min(32767, Math.round(listSample[index] * 32767)));
        }
        return listSample.length;
    },

    swMicrophoneStop__proxy: 'sync',
    swMicrophoneStop__deps: ['$swMicrophone'],
    swMicrophoneStop: (id) => {
        const stream = swMicrophone.mapStream[id];
        if (!stream) return;
        delete swMicrophone.mapStream[id];
        stream.bStopped = true;
        stream.listSample.length = 0;
        if (stream.node) stream.node.disconnect();
        if (stream.media) for (const track of stream.media.getTracks()) track.stop();
        stream.context.close().catch(() => {});
    },
});
