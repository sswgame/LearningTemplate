/**
 * @file WebPadMotion.js
 * @brief 웹에서 Sony · Switch 패드의 자이로를 WebHID 로 읽습니다(Emscripten JS 라이브러리). C++ 쪽은 Engine/Platform/Input/Web/WebPadMotion.cpp.
 * @details Gamepad API 에는 모션이 없다(https://w3c.github.io/gamepad/). 버튼 · 스틱은 Gamepad API 가 그대로 맡고 여기서는 HID 보고만 주고받는다.
 *          WebHID 는 Chromium 계열에만 있다(https://hid.spec.whatwg.org/). `requestDevice` 는 선택 창을 띄우고 transient activation 이 필요해서,
 *          이미 허락된 장치(`getDevices`)를 먼저 열고 묶인 장치가 없는 Sony · 닌텐도 패드가 보일 때 사용자 입력 안에서 패드마다 한 번만 청한다.
 *          `inputreport` 의 data 에는 report ID 가 없어 앞에 붙이고, `sendReport( reportId, data )` 도 ID 를 따로 받는다.
 *          Switch 패드는 초기화 명령을 주고받아야 자이로를 낸다 — Chromium 의 Gamepad 구현은 IMU 를 꺼 둔다
 *          (https://github.com/chromium/chromium/blob/main/device/gamepad/nintendo_controller.cc 의 `RequestEnableImu( false )`).
 *          Chromium 은 좌우 Joy-Con 을 패드 하나("Joy-Con L+R", 제품 200e)로 합쳐 내므로 그 칸에는 오른쪽 Joy-Con 을 묶는다.
 * shortcut: Gamepad API 와 HID 장치를 잇는 API 가 없어 vendor · product 가 같은 빈 장치를 차례로 묶는다. 같은 모델 둘은 버튼과 자이로의 짝이 뒤바뀔 수 있다.
 *           브라우저가 둘을 잇는 값을 내면 그것으로 묶는다.
 */
addToLibrary({
    // entries 의 원소: { device, owner(패드 칸, 없으면 -1), reports, feature, bOpen }
    $swWebPadMotion: { bInstalled: false, bAsking: false, entries: [], asked: [], maxReports: 64, vendors: [0x054c, 0x057e] },

    $swWebPadMotionMatches: (device, pad) => {
        const id = pad.id.toLowerCase();
        if (!id.includes(device.vendorId.toString(16).padStart(4, '0'))) return false;
        if (id.includes(device.productId.toString(16).padStart(4, '0'))) return true;
        return device.vendorId === 0x057e && device.productId === 0x2007 && id.includes('200e');
    },

    $swWebPadMotionFind__deps: ['$swWebPadMotion'],
    $swWebPadMotionFind: (padIndex) => swWebPadMotion.entries.find((entry) => entry.owner === padIndex),

    $swWebPadMotionOpen__deps: ['$swWebPadMotion'],
    $swWebPadMotionOpen: (device) => {
        const state = swWebPadMotion;
        const bSkip = !device || !state.vendors.includes(device.vendorId) || state.entries.some((entry) => entry.device === device);
        if (bSkip) return;
        const entry = { device, owner: -1, reports: [], feature: null, bOpen: false };
        state.entries.push(entry);
        (device.opened ? Promise.resolve() : device.open()).then(() => {
            // 끊겼다 다시 열어도 리스너가 겹치지 않게 속성 하나에 둔다
            device.oninputreport = (event) => {
                const bytes = new Uint8Array(event.data.byteLength + 1);
                bytes[0] = event.reportId;
                bytes.set(new Uint8Array(event.data.buffer, event.data.byteOffset, event.data.byteLength), 1);
                if (entry.reports.length >= state.maxReports) entry.reports.shift();
                entry.reports.push(bytes);
            };
            entry.bOpen = true;
        }).catch((error) => {
            console.warn('WebHID open failed: ' + error);
            state.entries = state.entries.filter((other) => other !== entry);
        });
    },

    $swWebPadMotionInstall__deps: ['$swWebPadMotion', '$swWebPadMotionOpen', '$swWebPadMotionMatches'],
    $swWebPadMotionInstall: () => {
        const state = swWebPadMotion;
        if (state.bInstalled || typeof navigator === 'undefined' || !navigator.hid) return;
        state.bInstalled = true;
        // Sony 는 패드 컬렉션만 고른다. 닌텐도는 USB 와 블루투스의 usage 가 달라 vendor 로만 거른다
        const filters = [{ vendorId: 0x054c, usagePage: 0x01, usage: 0x05 }, { vendorId: 0x057e }];
        navigator.hid.getDevices().then((list) => list.forEach(swWebPadMotionOpen));
        // 허락된 장치가 다시 붙으면(블루투스 절전 뒤) connect 가 온다 — getDevices 는 설치 때 한 번뿐이다
        navigator.hid.addEventListener('connect', (event) => swWebPadMotionOpen(event.device));
        navigator.hid.addEventListener('disconnect', (event) => {
            state.entries = state.entries.filter((entry) => entry.device !== event.device);
        });
        const ask = () => {
            if (state.bAsking) return;
            const isVendorPad = (pad) => state.vendors.some((vendor) => pad.id.toLowerCase().includes(vendor.toString(16).padStart(4, '0')));
            const isBound = (pad) => state.entries.some((entry) => entry.owner === pad.index || (entry.owner < 0 && swWebPadMotionMatches(entry.device, pad)));
            const keys = Array.from(navigator.getGamepads())
                .filter((pad) => pad && isVendorPad(pad) && !isBound(pad))
                .map((pad) => pad.id + '#' + pad.index)
                .filter((key) => !state.asked.includes(key));
            if (keys.length === 0) return;
            state.asked.push(...keys);
            state.bAsking = true;
            navigator.hid.requestDevice({ filters }).then(
                (list) => list.forEach(swWebPadMotionOpen),
                () => { state.asked = state.asked.filter((key) => !keys.includes(key)); }
            ).finally(() => { state.bAsking = false; });
        };
        for (const type of ['touchend', 'mousedown', 'keydown']) document.addEventListener(type, ask, true);
    },

    // 이 칸에 묶인 장치의 (vendor << 16 | product) 이고 없으면 0 이다. 묶인 것이 없으면 이 칸의 패드와 맞는 빈 장치를 묶는다
    swWebPadMotionAcquire__deps: ['$swWebPadMotion', '$swWebPadMotionInstall', '$swWebPadMotionFind', '$swWebPadMotionMatches'],
    swWebPadMotionAcquire: (padIndex) => {
        const state = swWebPadMotion;
        swWebPadMotionInstall();
        if (state.entries.length === 0) return 0;
        let entry = swWebPadMotionFind(padIndex);
        if (!entry) {
            const pad = navigator.getGamepads()[padIndex];
            entry = pad ? state.entries.find((other) => other.bOpen && other.owner < 0 && swWebPadMotionMatches(other.device, pad)) : undefined;
            if (entry) entry.owner = padIndex;
        }
        return entry ? ((entry.device.vendorId << 16) | entry.device.productId) : 0;
    },

    swWebPadMotionRelease__deps: ['$swWebPadMotionFind'],
    swWebPadMotionRelease: (padIndex) => {
        const entry = swWebPadMotionFind(padIndex);
        if (!entry) return;
        entry.owner = -1;
        entry.reports = [];
        entry.feature = null;
    },

    swWebPadMotionIsBluetooth__deps: ['$swWebPadMotionFind'],
    swWebPadMotionIsBluetooth: (padIndex) => {
        const entry = swWebPadMotionFind(padIndex);
        const bBluetooth = !!entry && entry.device.collections.some((collection) => collection.inputReports.some((report) => report.reportId === 0x31 || report.reportId === 0x11));
        return bBluetooth ? 1 : 0;
    },

    // 이 칸의 패드가 Chromium 이 합친 좌우 Joy-Con(제품 200e)이면 1 이다 — 세로로 쥔 자리로 읽는다
    swWebPadMotionIsJoyConPair: (padIndex) => {
        const pad = navigator.getGamepads()[padIndex];
        return pad && pad.id.toLowerCase().includes('200e') ? 1 : 0;
    },

    swWebPadMotionRequestFeature__deps: ['$swWebPadMotionFind'],
    swWebPadMotionRequestFeature: (padIndex, reportId) => {
        const entry = swWebPadMotionFind(padIndex);
        if (!entry) return;
        entry.feature = null;
        entry.device.receiveFeatureReport(reportId).then(
            (view) => { entry.feature = new Uint8Array(view.buffer, view.byteOffset, view.byteLength); },
            () => { entry.feature = new Uint8Array(0); });
    },

    swWebPadMotionTakeFeature__deps: ['$swWebPadMotionFind'],
    swWebPadMotionTakeFeature: (padIndex, pBuffer, capacity) => {
        const entry = swWebPadMotionFind(padIndex);
        if (!entry || entry.feature === null) return 0;
        const feature = entry.feature;
        entry.feature = null;
        if (feature.length === 0) return -1;
        const size = Math.min(feature.length, capacity);
        HEAPU8.set(feature.subarray(0, size), pBuffer);
        return size;
    },

    swWebPadMotionTakeReport__deps: ['$swWebPadMotionFind'],
    swWebPadMotionTakeReport: (padIndex, pBuffer, capacity) => {
        const entry = swWebPadMotionFind(padIndex);
        const report = entry ? entry.reports.shift() : undefined;
        if (!report) return 0;
        const size = Math.min(report.length, capacity);
        HEAPU8.set(report.subarray(0, size), pBuffer);
        return size;
    },

    // 첫 바이트가 report ID 인 출력 보고를 보낸다. 장치에 없는 보고(블루투스 패드의 USB 명령 0x80)는 거절되고, 답이 없는 것으로 둔다
    swWebPadMotionSendReport__deps: ['$swWebPadMotionFind'],
    swWebPadMotionSendReport: (padIndex, pBytes, size) => {
        const entry = swWebPadMotionFind(padIndex);
        if (!entry || size < 1) return;
        entry.device.sendReport(HEAPU8[pBytes], HEAPU8.slice(pBytes + 1, pBytes + size)).catch(() => {});
    },
});
