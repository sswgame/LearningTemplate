/**
 * @file WebPadMotion.js
 * @brief 웹에서 Sony 패드의 자이로를 WebHID 로 읽습니다(Emscripten JS 라이브러리). C++ 쪽은 Engine/Platform/Input/Web/WebPadMotion.cpp.
 * @details Gamepad API 에는 모션이 없다(https://w3c.github.io/gamepad/). 버튼 · 스틱은 Gamepad API 가 그대로 맡고 여기서는 HID 보고만 받는다.
 *          WebHID 는 Chromium 계열에만 있다. `requestDevice` 는 선택 창을 띄우고 transient activation 이 필요해서, 이미 허락된 장치(`getDevices`)를 먼저 열고
 *          없으면 센서를 원하고 Sony 패드가 보일 때 사용자 입력 안에서 한 번만 청한다. 고르지 않으면 빈 배열로 끝난다.
 *          `inputreport` 의 data 에는 report ID 가 없어 앞에 붙인다. https://wicg.github.io/webhid/
 * shortcut: 장치 하나만 연다. Gamepad API 와 HID 장치를 잇는 API 가 없어 vendor · product 가 같은 첫 칸에 묶으므로 같은 패드 둘은 구분하지 못한다.
 *           Switch 패드는 명령 왕복이 필요해 열지 않는다. 웹에서 여러 패드나 Switch 자이로가 필요해지면 늘린다.
 */
addToLibrary({
    $swWebPadMotion: { bInstalled: false, bAsked: false, bOpening: false, device: null, owner: -1, reports: [], feature: null, maxReports: 64, vendor: 0x054c },

    $swWebPadMotionOpen__deps: ['$swWebPadMotion'],
    $swWebPadMotionOpen: (device) => {
        const state = swWebPadMotion;
        if (!device || state.device || state.bOpening) return;
        state.bOpening = true;
        device.open().then(() => {
            // 끊겼다 다시 열어도 리스너가 겹치지 않게 속성 하나에 둔다
            device.oninputreport = (event) => {
                const bytes = new Uint8Array(event.data.byteLength + 1);
                bytes[0] = event.reportId;
                bytes.set(new Uint8Array(event.data.buffer, event.data.byteOffset, event.data.byteLength), 1);
                if (state.reports.length >= state.maxReports) state.reports.shift();
                state.reports.push(bytes);
            };
            state.device = device;
        }).catch((error) => console.warn('WebHID open failed: ' + error)).finally(() => { state.bOpening = false; });
    },

    $swWebPadMotionInstall__deps: ['$swWebPadMotion', '$swWebPadMotionOpen'],
    $swWebPadMotionInstall: () => {
        const state = swWebPadMotion;
        if (state.bInstalled || typeof navigator === 'undefined' || !navigator.hid) return;
        state.bInstalled = true;
        const filters = [{ vendorId: state.vendor, usagePage: 0x01, usage: 0x05 }];
        navigator.hid.getDevices().then((list) => swWebPadMotionOpen(list.find((device) => device.vendorId === state.vendor)));
        // 허락된 장치가 다시 붙으면(블루투스 절전 뒤) connect 가 온다 — getDevices 는 설치 때 한 번뿐이다
        navigator.hid.addEventListener('connect', (event) => {
            if (event.device.vendorId === state.vendor) swWebPadMotionOpen(event.device);
        });
        navigator.hid.addEventListener('disconnect', (event) => {
            if (event.device !== state.device) return;
            state.device = null;
            state.owner = -1;
            state.reports = [];
            state.feature = null;
        });
        const ask = () => {
            if (state.device || state.bOpening || state.bAsked) return;
            const bSonyPad = Array.from(navigator.getGamepads()).some((pad) => pad && pad.id.toLowerCase().includes('054c'));
            if (!bSonyPad) return;
            state.bAsked = true;
            navigator.hid.requestDevice({ filters }).then(
                (list) => swWebPadMotionOpen(list[0]),
                () => { state.bAsked = false; });
        };
        for (const type of ['touchend', 'mousedown', 'keydown']) document.addEventListener(type, ask, true);
    },

    swWebPadMotionAcquire__deps: ['$swWebPadMotion', '$swWebPadMotionInstall'],
    swWebPadMotionAcquire: (padIndex) => {
        const state = swWebPadMotion;
        swWebPadMotionInstall();
        const device = state.device;
        if (!device) return 0;
        if (state.owner < 0) {
            const pad = navigator.getGamepads()[padIndex];
            const id = pad ? pad.id.toLowerCase() : '';
            if (id.includes('054c') && id.includes(device.productId.toString(16).padStart(4, '0'))) state.owner = padIndex;
        }
        return state.owner === padIndex ? device.productId : 0;
    },

    swWebPadMotionRelease__deps: ['$swWebPadMotion'],
    swWebPadMotionRelease: (padIndex) => {
        if (swWebPadMotion.owner === padIndex) swWebPadMotion.owner = -1;
    },

    swWebPadMotionIsBluetooth__deps: ['$swWebPadMotion'],
    swWebPadMotionIsBluetooth: () => {
        const device = swWebPadMotion.device;
        const bBluetooth = !!device && device.collections.some((collection) => collection.inputReports.some((report) => report.reportId === 0x31 || report.reportId === 0x11));
        return bBluetooth ? 1 : 0;
    },

    swWebPadMotionRequestFeature__deps: ['$swWebPadMotion'],
    swWebPadMotionRequestFeature: (reportId) => {
        const state = swWebPadMotion;
        state.feature = null;
        state.device.receiveFeatureReport(reportId).then(
            (view) => { state.feature = new Uint8Array(view.buffer, view.byteOffset, view.byteLength); },
            () => { state.feature = new Uint8Array(0); });
    },

    swWebPadMotionTakeFeature__deps: ['$swWebPadMotion'],
    swWebPadMotionTakeFeature: (pBuffer, capacity) => {
        const feature = swWebPadMotion.feature;
        if (feature === null) return 0;
        swWebPadMotion.feature = null;
        if (feature.length === 0) return -1;
        const size = Math.min(feature.length, capacity);
        HEAPU8.set(feature.subarray(0, size), pBuffer);
        return size;
    },

    swWebPadMotionTakeReport__deps: ['$swWebPadMotion'],
    swWebPadMotionTakeReport: (pBuffer, capacity) => {
        const report = swWebPadMotion.reports.shift();
        if (!report) return 0;
        const size = Math.min(report.length, capacity);
        HEAPU8.set(report.subarray(0, size), pBuffer);
        return size;
    },
});
