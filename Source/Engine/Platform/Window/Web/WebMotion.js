/**
 * @file WebMotion.js
 * @brief 웹 모션 센서 권한 요청(Emscripten JS 라이브러리). C++ 쪽은 Engine/Platform/Window/Web/WebWindow.cpp.
 * @details `DeviceMotionEvent.requestPermission` 은 권한이 "prompt" 일 때 transient activation 이 없으면 NotAllowedError 로 거절한다. 그래서 원한다고 알려 온 뒤의
 *          첫 사용자 입력 처리 안에서 부른다. 이 함수가 없는 브라우저는 청할 것이 없다. 허락이든 거절이든 답을 받으면 다시 청하지 않는다.
 *          입력 종류는 HTML 의 activation-triggering input event 다. keydown 의 Esc 처럼 활성화를 주지 않는 입력은 요청이 거절돼 다음 입력에서 다시 청한다.
 *          https://w3c.github.io/deviceorientation/#dom-devicemotionevent-requestpermission
 *          https://html.spec.whatwg.org/multipage/interaction.html#activation-triggering-input-event
 */
addToLibrary({
    $swWebMotion: { bWanted: false, bInstalled: false, bAsking: false, bAnswered: false },

    swWebMotionSetWanted__deps: ['$swWebMotion'],
    swWebMotionSetWanted: (bWanted) => {
        swWebMotion.bWanted = bWanted !== 0;
        if (!swWebMotion.bWanted || swWebMotion.bInstalled) return;
        if (typeof DeviceMotionEvent === 'undefined' || typeof DeviceMotionEvent.requestPermission !== 'function') return;
        const ask = () => {
            if (!swWebMotion.bWanted || swWebMotion.bAsking || swWebMotion.bAnswered) return;
            swWebMotion.bAsking = true;
            DeviceMotionEvent.requestPermission().then(
                () => { swWebMotion.bAnswered = true; },
                () => { swWebMotion.bAsking = false; });
        };
        for (const type of ['touchend', 'mousedown', 'keydown']) document.addEventListener(type, ask, true);
        swWebMotion.bInstalled = true;
    },
});
