/**
 * @file Engine/Input/Map/GameInputView.h
 * @brief 게임 코드가 입력을 읽는 창구입니다. 먼저 가져간 입력(런타임 UI 가 먹은 입력, 모달 · 로딩 화면)을 걸러 돌려주는 읽기 전용 뷰, 그 포획 질의, 공용 액션 이름 표.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    class InputMap;
} // namespace sw

namespace sw
{
    /**
     * @struct CommonInputActions
     * @brief 여러 게임이 같은 뜻으로 쓰는 공용 입력 액션 이름의 표입니다. 정의(키)는 `Content/common/input/` 의 입력 맵 파일이 갖습니다.
     * @details 코드가 공용 이름을 적어야 할 때(프로퍼티의 초기값, 씬 데이터로 받지 않는 디렉터) 글자를 흩지 않고 여기서 읽습니다. 씬 · 프리팹 · 시나리오는 데이터에 이름을 그대로 적습니다.
     *          표와 파일이 맞는지는 테스트(`InputMapSourceListTest`)가 봅니다. 이름 규칙(공용은 접두어 없음, 한 게임 것은 접두어)은 `docs/agents/DataInheritance.md` "입력 맵 묶음" 절.
     *          상용 엔진: 언리얼의 Native Gameplay Tag(`InputTag_Move`) 표, Godot 의 기본 액션 이름(`ui_accept`)과 같은 자리입니다.
     */
    struct CommonInputActions
    {
        static constexpr const utf8* kMove            = "Move";
        static constexpr const utf8* kJump            = "Jump";
        static constexpr const utf8* kSprint          = "Sprint";
        static constexpr const utf8* kLook            = "Look";
        static constexpr const utf8* kToggleMouseLock = "ToggleMouseLock";
        static constexpr const utf8* kCameraPan       = "Camera.Pan";
        static constexpr const utf8* kCameraRotate    = "Camera.Rotate";
        static constexpr const utf8* kCameraLook      = "Camera.Look";
        static constexpr const utf8* kCameraLookHold  = "Camera.LookHold";
        static constexpr const utf8* kCameraZoom      = "Camera.Zoom";
        static constexpr const utf8* kInteract        = "Interact";
        static constexpr const utf8* kStatus          = "Status";
        static constexpr const utf8* kPause           = "Pause";
        static constexpr const utf8* kSlower          = "Slower";
        static constexpr const utf8* kFaster          = "Faster";
        static constexpr const utf8* kFastForward     = "FastForward";
    };
} // namespace sw

namespace sw
{
    /**
     * @class IInputCaptureQuery
     * @brief 게임 입력을 먼저 가져간 쪽(런타임 UI)에게 묻는 창구입니다. 조종자 · 카메라 · 게임 모드가 UI 를 몰라도 메뉴가 먹은 입력을 거릅니다. 게임 스레드에서 부릅니다.
     * @details 언리얼의 입력 소비 · 유니티 `EventSystem.IsPointerOverGameObject` 자리입니다. 구현은 `UISubsystem` 이고 서지 않았으면 모두 false 입니다. 없으면(UI 를 넣지 않은 하네스) 칸이 비고 거르지 않습니다.
     *          서브시스템 칸의 정의는 Input 폴더에 있어 UI 폴더를 짓지 않는 구성에서도 칸을 읽는 쪽이 링크됩니다.
     */
    class SW_API IInputCaptureQuery
    {
    public:
        virtual ~IInputCaptureQuery() = default;

        /** @brief 모달 · 로딩 화면처럼 게임 입력을 통째로 막는 것이 떠 있으면 true 입니다. */
        [[nodiscard]] virtual bool isGameInputCaptured() const = 0;
        /** @brief @p action 의 물리 입력을 이미 먹었으면(메뉴에서 누른 패드 A, 위젯이 받은 클릭) 뗄 때까지 true 입니다. */
        [[nodiscard]] virtual bool isActionCaptured( const InputMap& inputMap, const hashed_string& action ) const = 0;
        /** @brief 커서를 바라면(메뉴가 열렸다) true 입니다 — 마우스 잠금 · 시선을 쉽니다. */
        [[nodiscard]] virtual bool shouldShowCursor() const = 0;

        SW_SUBSYSTEM_SLOT( IInputCaptureQuery, Optional, GameVisible );
    };
} // namespace sw

namespace sw
{
    /**
     * @class GameInputView
     * @brief 입력 맵의 읽기 질의(`wasActionTriggered` · `wasActionPressed` · `isActionDown` · `getAxis1D` · `getVector2D`)와 같은 이름 · 같은 뜻인데,
     *        먼저 가져간 액션(`IInputCaptureQuery::isActionCaptured`)이거나 게임 입력이 막힌 상태(`isGameInputCaptured`)이면 "누르지 않음"(false, 0)을 돌려줍니다.
     * @details 게임이 입력을 읽는 곳은 셋뿐이고 셋 다 이것을 만들어 읽는다 — 폰은 플레이어 조종자(`PlayerControllerComponent`)가 의도로, 디렉터는 같은 오브젝트의 뷰
     *          (`GameModeViewComponent` 가 넘기는 `GameModeInput`)가 명령으로, 카메라는 자기 액션으로. 디렉터는 입력을 읽지 않는다 — 전용 서버 · 봇 · 사람이 같은 명령을 받는다.
     *          메뉴에서 누른 패드 A, 위젯이 받은 클릭이 게임으로 새지 않는다
     *          (언리얼의 입력 소비, 유니티의 `EventSystem.IsPointerOverGameObject` 에 해당). 질의가 없으면(하네스) 입력 맵을 그대로 읽는다.
     *          값 복사가 싸고 프레임을 넘겨 들지 않는다 — 입력 맵과 질의 포인터만 든다.
     */
    class SW_API GameInputView
    {
    public:
        /** @param pCapture 먼저 가져간 입력을 알려 줄 질의입니다(nullptr 이면 거르지 않습니다). */
        GameInputView( const InputMap& inputMap, const IInputCaptureQuery* pCapture );

        bool    wasActionTriggered( const hashed_string& action ) const;
        bool    wasActionPressed( const hashed_string& action ) const;
        bool    isActionDown( const hashed_string& action ) const;
        float32 getAxis1D( const hashed_string& action ) const;
        float2  getVector2D( const hashed_string& action ) const;

        /** @brief 이 액션을 먼저 가져갔거나 게임 입력이 막혀 있으면 true 입니다. */
        bool isActionBlocked( const hashed_string& action ) const;

    private:
        const InputMap&           _inputMap;
        const IInputCaptureQuery* _pCapture;
    };
} // namespace sw
