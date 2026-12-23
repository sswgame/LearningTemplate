/**
 * @file PlayerControllerComponent.h
 * @brief 로컬 플레이어 조종자를 정의합니다.
 * @details 입력을 매핑(InputMap)으로 의도로 바꾼다. 매핑 층을 읽는 유일한 조종자이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBase.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Curve/BlendCurve.h"
#include "Engine/Platform/Input/Map/GameInputView.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InputMap;
} // namespace sw

namespace sw
{
    /**
     * @brief 로컬 플레이어의 빙의가 바뀌었습니다(`PlayerControllerComponent`). 놓기만 했으면 `_pawn` 이 무효입니다.
     * @details "game" 채널(`GameEventUtil::send`)에 냅니다. 미니맵(`MinimapComponent`)이 받아 조종하는 폰을 따라갑니다.
     */
    struct SW_GAME_API PossessionChangedEvent final : EventBase
    {
        GameObjectHandle _controller{};   ///< 플레이어 조종자의 오브젝트
        GameObjectHandle _previousPawn{}; ///< 앞서 쥐었던 폰의 오브젝트(없으면 무효)
        GameObjectHandle _pawn{};         ///< 지금 쥔 폰의 오브젝트(놓았으면 무효)
        uint32           _playerIndex{ 0 };
        SW_DECLARE_GAMEPLAY_EVENT( PossessionChangedEvent );
    };

    /**
     * @class PlayerControllerComponent
     * @brief 로컬 플레이어 하나를 맡는 조종자입니다. 입력 맵의 액션을 폰의 스키마 이름대로 읽어 의도를 만듭니다.
     * @details 언리얼의 `APlayerController` 와 Enhanced Input 에 해당한다.
     *          빙의하면 폰의 입력 레이어를 넣고, 같은 플레이어의 카메라 매니저 뷰 타깃을 폰으로 옮기고(`_viewBlend`), `PossessionChangedEvent` 를 낸다.
     *          시선(폰의 `Look Action`, 2D)은 감도를 곱해 조종 회전에 더하고, 피치를 폰의 상한에서 자른다. 화면 아래(+y)로 끌면 아래를 본다.
     *          폰 스키마에 있는데 입력 맵에 없는 버튼과 아날로그는 처음 쥘 때 한 번 경고한다. 조용히 안 눌리면 안 되기 때문이다.
     *
     *          마우스 잠금: 폰이 바라면(`PawnComponent::needsMouseLock`, 1인칭) 쥘 때 커서를 창 가운데에 잠그고 숨긴다.
     *          잠금 토글 액션(`_mouseLockAction`, 기본 `ToggleMouseLock`, Esc)이 해제하고 다시 적용한다. 빙의를 풀거나 지워질 때 적용한 잠금을 해제한다.
     *          그런 폰의 시선은 잠금이 실제로 적용된 동안만 쌓는다(`InputSubsystem::isMouseLockActive`).
     *          포커스 밖, Alt, 개발 콘솔, 클릭 전에는 풀린 커서를 움직여도 화면이 돌지 않는다.
     *          배타 가상 입력은 OS 포인터를 쥐지 않으므로 잠금 요청만 본다.
     *          이 모두를 조종 시스템 단계(게임 스레드)에서 바꾼다.
     *
     *          UI 와의 경계는 이 조종자 한 곳이다.
     *          런타임 UI 가 먹은 입력(`GameInputView` 가 거른다, 메뉴에서 누른 패드 A, 위젯이 받은 클릭)은 뗄 때까지 의도에 넣지 않는다.
     *          모달이나 로딩 화면이 떠 있으면(`IInputCaptureQuery::isGameInputCaptured`) 의도가 0 이고 잠금 토글도 받지 않는다. 조종 회전은 남는다.
     *          활성 화면이 커서를 바라면(`needsCursor`) 마우스 잠금을 쉬고 시선을 쌓지 않는다. 화면이 닫히면 요청해 둔 잠금으로 돌아간다.
     */
    REFLECT( Category = "Control", DisplayName = "Player Controller", Tooltip = "Local player: InputMap actions -> control intent; moves the view target and input layer with possession" )
    class SW_GAME_API PlayerControllerComponent : public ControllerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PlayerControllerComponent );

        explicit PlayerControllerComponent( GameObject& owner );
        ~PlayerControllerComponent() override = default;

        void produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent ) override;

        uint32  getPlayerIndex() const { return _playerIndex; }
        void    setPlayerIndex( uint32 playerIndex ) { _playerIndex = playerIndex; }
        float32 getLookSensitivity() const { return _lookSensitivity; }
        void    setLookSensitivity( float32 sensitivity ) { _lookSensitivity = sensitivity; }

    protected:
        /** @brief 입력 레이어를 넣고, 뷰 타깃을 옮기고, 빙의 이벤트를 냅니다. */
        void onPossessed( PawnComponent& pawn ) override;
        /** @brief 넣었던 입력 레이어를 뺍니다. 폰을 바꾸는 중이 아니면 빙의 해제 이벤트를 냅니다. */
        void onUnpossessed( PawnComponent& pawn ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 폰 스키마의 이름 중 입력 맵에 없는 것을 경고합니다. 폰마다 한 번만 경고합니다. */
        void warnMissingActions( const PawnComponent& pawn, const InputMap& inputMap );
        /** @brief "game" 채널에 빙의 이벤트를 냅니다. */
        void sendPossessionChanged( const GameObjectHandle& pawnObject );
        /** @brief 잠금과 커서 숨김을 @p bLocked 로 맞춥니다. 이 조종자가 건 것만 풉니다. */
        void applyMouseLock( InputSubsystem& input, bool bLocked );

    private:
        PROPERTY( Category = "Player", DisplayName = "View Blend", Tooltip = "Blend used when the view target follows possession" )
        BlendCurveDef _viewBlend{};
        PROPERTY( Category = "Player", DisplayName = "Player Index", Min = 0, Max = 3, Tooltip = "Local player this controller serves" )
        uint32 _playerIndex{ 0 };
        PROPERTY( Category = "Player", DisplayName = "Look Sensitivity", Min = 0.0, Tooltip = "Radians per unit of the pawn's look action (mouse pixels, stick)" )
        float32 _lookSensitivity{ 0.0022f };
        PROPERTY( Category = "Player", DisplayName = "Mouse Lock Action", Tooltip = "InputMap action that releases and re-locks the cursor of a pawn that wants mouse lock (Esc)" )
        hashed_string _mouseLockAction{ CommonInputActions::kToggleMouseLock };

        PROPERTY( Transient )
        vector<Subscription> _listPawnLayer; ///< 빙의한 폰의 입력 레이어(`InputMap::pushLayer`)
        Subscription         _mouseLock;     ///< 이 조종자가 쥔 마우스 잠금(`InputSubsystem::claimMouseLock`)
        PROPERTY( Transient )
        GameObjectHandle _previousPawn; ///< 마지막으로 놓은 폰의 오브젝트(이벤트의 앞 폰)
        PROPERTY( Transient )
        TComponentHandle<PawnComponent> _warnedPawn; ///< 빠진 액션을 이미 경고한 폰
        PROPERTY( Transient )
        uint8 _bMouseLockRequested : 1; ///< 빙의한 폰을 위해 잠금을 유지하려 한다(토글 액션이 뒤집는다)
        PROPERTY( Category = "Player", DisplayName = "Manage View Target", Tooltip = "Move this player's camera manager view target to the possessed pawn" )
        uint8                  _bManageViewTarget : 1;
        [[maybe_unused]] uint8 _reserved          : 6;
    };
} // namespace sw
