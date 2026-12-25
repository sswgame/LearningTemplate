/**
 * @file AutomationStepParams.h
 * @brief 엔진 시나리오 단계의 인자 스키마입니다 — 받는 속성 · 필수 · 범위 · 기본값이 `PROPERTY` 한 곳에 있습니다(`AutomationStep::readProperties`).
 * @details 언리얼 자동화 스펙의 `USTRUCT` 인자와 같은 자리입니다. 칸 사이 의미 검사(`.png` 끝 · 등록된 명령 이름)만 단계의 검사 함수가 손으로 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `PostWindowMessage` 가 보내는 창 메시지입니다. */
    ENUM()
    enum class AutomationWindowMessage : uint8
    {
        ActivateInactive,
        ActivateActive,
        KillFocus,
        SetFocus,
        Close,
        LeftButtonDownClient,
        LeftButtonUpClient,
    };

    /** @brief `PostWindowMessage` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationWindowMessageParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AutomationWindowMessage _message{ AutomationWindowMessage::ActivateInactive };
    };

    /** @brief `SimulateAppSuspend` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationAppSuspendParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Main loop ticks the app stays suspended; the scenario does not run during them" )
        uint32 _ticks{ 0 };
    };

    /**
     * @brief `SendInput` 의 인자입니다 — OS 입력 큐에 상대 마우스 이동을 넣는다(Win32 `SendInput` + `MOUSEEVENTF_MOVE`).
     * @details 창 메시지(`PostWindowMessage`)와 달리 OS 입력 스택을 지나므로 원시 입력(WM_INPUT)도 난다 — 커서 잠금 중 시선이 원시 델타로 도는지 볼 때 쓴다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSendInputParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Relative mouse motion per event along X (mickeys)" )
        int32 _dx{ 0 };
        PROPERTY( Tooltip = "Relative mouse motion per event along Y (mickeys)" )
        int32 _dy{ 0 };
        PROPERTY( Min = 1, Max = 256, Tooltip = "Events sent in one step" )
        uint32 _count{ 1 };
    };

    /** @brief `DispatchDOMEvent` 가 내는 DOM 이벤트입니다. `AutomationDOMEvent.js` 는 열거자 이름 글로 받는다. */
    ENUM()
    enum class AutomationDOMEventKind : uint8
    {
        KeyDown = 0,    ///< `_value` 는 `KeyboardEvent.code`("Tab" · "Backspace")
        KeyUp,          ///< 같은 키를 뗀다
        Text,           ///< 조합 없는 확정 글(`input` · insertText)
        Composition,    ///< 조합 중 글 전체(`compositionupdate`)
        CompositionEnd, ///< 확정(`compositionend`)
        PointerMove,    ///< 캔버스 안 (`_x`, `_y`) 비율 자리
        PointerDown,
        PointerUp,
    };

    /** @brief `DispatchDOMEvent` 의 인자입니다 — 브라우저 페이지에 DOM 이벤트를 낸다(웹 창의 입력 길 전체를 지난다). 웹 밖에서는 건너뜀이다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationDOMEventParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AutomationDOMEventKind _kind{ AutomationDOMEventKind::KeyDown };
        PROPERTY( Tooltip = "KeyboardEvent.code for keys, the text for text and composition events" )
        string _value{};
        PROPERTY( Min = 0, Max = 1, Tooltip = "Pointer position inside the canvas, 0 left to 1 right" )
        float32 _x{ 0.5f };
        PROPERTY( Min = 0, Max = 1, Tooltip = "Pointer position inside the canvas, 0 top to 1 bottom" )
        float32 _y{ 0.5f };
    };

    /** @brief `ExpectCursorClip` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationCursorClipParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "locked", Tooltip = "true expects the cursor clipped inside the client area, false expects it free on the whole screen" )
        bool _bLocked{ false };
    };

    /** @brief 파일 하나를 쓰는 단계(`CaptureWindow` · `EndFrameStats` · `DumpUILayout`)의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationFileStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
    };

    /** @brief `<Scratch from as>` 의 인자입니다 — 원본 폴더(추적 중인 픽스처)와 사본 폴더(`scratch/…`). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationScratchParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _from; ///< 폴더(정체성이 없다)나 사본 원본 하나
        PROPERTY( Required )
        string _as{}; ///< 만들 사본 자리(`scratch/…`) — 아직 없는 자리라 글이다
    };

    /** @brief `<AdvanceSimulation frames [render]>` 의 인자입니다. 고정 프레임 시간이 있는지는 읽는 쪽(`AutomationScenario`)이 본다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationAdvanceSimulationParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1, Tooltip = "Simulation frames to advance" )
        uint32 _frames{ 1 };
        PROPERTY( Name = "render", Tooltip = "true draws every frame; by default only the last few frames are drawn" )
        bool _bRender{ false };
    };

    /** @brief `<AllowLog id reason>` 의 인자입니다. 빈 글 · 와일드카드는 읽는 쪽이 거절한다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationAllowLogParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Log id this scenario may emit" )
        string _id{};
        PROPERTY( Required, Tooltip = "Why the log is allowed here" )
        string _reason{};
    };

    /** @brief `<Launch variable value>` 의 인자입니다. `gv_` 앞머리 · 공백 없는 값 · 중복은 읽는 쪽이 본다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationLaunchParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _variable{};
        PROPERTY( Required )
        string _value{};
    };

    /** @brief `LoadScene` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationLoadSceneParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _path; ///< 씬(GUID, 작업 사본 `scratch/…` 과 없는 씬을 일부러 여는 단계는 경로 글)
        PROPERTY( Min = 1 )
        optional<uint32> _timeoutFrames{}; ///< 비우면 단계의 기본 시한(`SceneAutomationSteps.cpp`)
    };

    /**
     * @brief `PlaySequence` · `WaitSequence` · `SkipSequence` 의 인자입니다.
     * @details 재생 칸(`PlaySequence` 만 본다)은 컴포넌트의 공개 설정을 그대로 거는 것이다. 비우면 씬에 적힌 값으로 튼다. 열거 칸은 읽을 때(시작 검사) 이름을 확인한다.
     *          범위는 둘 다 0 이면 시퀀스 전체다(재생기는 시작 < 끝이 아닌 범위를 거절하므로 0..0 은 범위가 아니다).
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSequenceStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _object{};
        PROPERTY( Min = 1 )
        optional<uint32> _timeoutFrames{}; ///< 비우면 단계의 기본 시한(`SceneAutomationSteps.cpp`)
        PROPERTY( Min = 0.0, Tooltip = "PlaySequence: play rate above 0 (0 keeps the scene's rate)" )
        float32 _rate{ 0.0f };
        PROPERTY( Tooltip = "PlaySequence: Forward plays from the start, Reverse from the end" )
        PlayDirection _direction{ PlayDirection::Forward };
        PROPERTY( Tooltip = "PlaySequence: loop mode; empty keeps the scene's mode" )
        optional<LoopMode> _loop{};
        PROPERTY( Tooltip = "PlaySequence: player movement; empty keeps the scene's policy" )
        optional<SequencePlayerMovement> _movement{};
        PROPERTY( Tooltip = "PlaySequence: first frame of the playback range (with rangeEnd; both 0 play the whole sequence)" )
        int32 _rangeStart{ 0 };
        PROPERTY( Tooltip = "PlaySequence: last frame of the playback range" )
        int32 _rangeEnd{ 0 };
    };

    /** @brief `DevCommand` 가 기대하는 명령 결과입니다. 거절을 확인하는 단계는 `Failed` 를 적는다(답 글을 찾지 않는다). */
    ENUM()
    enum class AutomationDevCommandResult : uint8
    {
        Succeeded,
        Failed,
    };

    /** @brief `DevCommand` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationDevCommandParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _line{};
        PROPERTY( Tooltip = "Result the command must give; Failed checks a refusal" )
        AutomationDevCommandResult _expect{ AutomationDevCommandResult::Succeeded };
    };

    /** @brief `ResizeWindow` 의 인자입니다(픽셀). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationResizeWindowParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1, Max = constant::texture::kMaxDimension2D )
        uint32 _width{ 1 };
        PROPERTY( Required, Min = 1, Max = constant::texture::kMaxDimension2D )
        uint32 _height{ 1 };
    };

    /** @brief `SwapBackend` 의 인자입니다(`RHIBackendInfoTable::findByCommandLineName` 의 이름 · `other` · `start`). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSwapBackendParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _backend{};
    };

    /** @brief 액션 단계가 고를 입력 장치입니다. `Any` 면 입력 맵의 첫 바인딩입니다. */
    ENUM()
    enum class AutomationActionDevice : uint8
    {
        Any,
        Keyboard,
        Mouse,
        Gamepad,
    };

    /** @brief `ActionPress` · `ActionRelease` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationActionButtonParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        AutomationActionDevice _device{ AutomationActionDevice::Any };
    };

    /** @brief `Action` 의 인자입니다. 누르는 길이와 간격은 프레임 또는 초 둘 중 하나로 적습니다(적지 않은 칸은 비어 있다). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        optional<uint32> _hold{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _holdTime{};
        PROPERTY()
        uint32 _count{ 1 };
        PROPERTY()
        optional<uint32> _interval{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _intervalTime{};
        PROPERTY()
        AutomationActionDevice _device{ AutomationActionDevice::Any };
    };

    /** @brief `ActionAxis` 의 인자입니다. 길이는 프레임 또는 초 둘 중 하나로 적습니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationActionAxisParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY()
        optional<uint32> _frames{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _holdTime{};
        PROPERTY()
        AutomationActionDevice _device{ AutomationActionDevice::Any };
    };

    /** @brief `RebuildModule` 의 인자입니다. 다시 지을 모듈 타깃(실린 모듈 이름)과 판(`Config/Dev/DevConfig.json:_moduleRebuildVariants` 의 이름, 비우면 지금 소스 그대로 다시 짓는다). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationRebuildModuleParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        string _variant{};
    };

    /**
     * @brief `OverwriteConfig` 의 인자입니다. `Config/` 아래 파일(상대 경로)과 그 자리에 쓸 글의 에셋(비우면 지금 글을 그대로 다시 쓴다. 바꾸지 않은 저장이다).
     * @details 칸 이름이 `file` 이 아니라 `configFile` 이다 — `file` · `path` 속성은 에셋 경로로 읽혀(참조 검사) `Config/` 의 파일이 "없는 에셋" 이 된다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationOverwriteConfigParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _configFile{};
        PROPERTY()
        DataPath _from;
    };

    /** @brief 폰을 `frames` 틱 동안 모는 단계(`_bDrivesPawn`)의 칸입니다. 시나리오 읽기가 같은 폰의 다음 단계를 뒤 프레임으로 넘길 때 이 칸을 읽는다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationPawnDriveParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pawn{};
        PROPERTY( Min = 1, Max = 36000 )
        uint32 _frames{ 1 }; ///< 의도 목록을 이 수만큼 한 번에 만든다. 상한(60 Hz 로 10 분)이 없으면 오타가 수백 GB 할당으로 멈춘다
    };

    /**
     * @brief 판정이 백엔드에 달릴 수 있는 에디터 단계의 칸입니다 — true 면 백엔드 나누기가 모든 백엔드에서 그 시나리오를 돕니다(`AutomationPerBackend`).
     * @details 패널 · 글자만 찍은 캡처는 적지 않는다. 자체 테스트(`EditorSelfTestParams`)는 같은 이름의 필수 칸을 따로 갖는다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationEveryBackendParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "everyBackend" )
        optional<bool> _bEveryBackend{};
    };

    /** @brief 인자가 없는 단계의 스키마입니다 — 적힌 속성은 모두 오타입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationNoParams
    {
        REFLECT_BODY();
    };
} // namespace sw
