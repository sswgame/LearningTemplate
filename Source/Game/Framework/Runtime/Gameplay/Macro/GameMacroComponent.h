/**
 * @file GameMacroComponent.h
 * @brief 캐릭터의 스킬 매크로입니다. 행동은 `QuickSlotComponent` 가 내고, 퀵슬롯의 매크로 칸 · 개발 명령 · 편집 화면이 이 컴포넌트를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/WeakRef.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Macro/GameMacro.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GameMacroComponent
     * @brief 매크로 목록과 지금 도는 하나를 듭니다. 같은 매크로를 다시 누르면 멈춥니다. 행동은 게임 스레드의 틱 뒤 작업에서 냅니다.
     * @details 온라인에서 쿨다운 · 속도는 서버의 어빌리티 · 인벤토리 명령이 판정한다(매크로는 누름을 대신할 뿐이다).
     */
    REFLECT( Category = "Framework", DisplayName = "Skill Macros", Tooltip = "Named skill and item sequences the character can run" )
    class SW_GAME_API GameMacroComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GameMacroComponent );

        static constexpr bool kStateBytesRoot = true;
        /** @brief 콘텐츠 규칙이 이 id 를 0 으로 정하면 매크로를 걸 수 없습니다(대전 방 규칙). */
        static constexpr const utf8* kAllowedOption = "macro.allowed";

        explicit GameMacroComponent( GameObject& owner );
        ~GameMacroComponent() override;

        /** @brief 저장된 것이 없으면 `_listDefault` 로 채웁니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        const GameMacro*         findMacro( const hashed_string& name ) const;
        const vector<GameMacro>& getMacros() const { return _listMacro; }
        const GameMacroPolicy&   getPolicy() const { return _policy; }

        /** @brief 매크로를 겁니다(도는 중이면 멈춘다). 없거나 금지면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool run( const hashed_string& name );
        FUNCTION( Category = "Macro", DevCommand )
        void stop() { _runner.stop(); }
        /** @brief 게임의 조준 · 자동 사냥이 대상 유무와 거리(m, 대상이 없으면 안 쓴다)를 알립니다. */
        FUNCTION( Category = "Macro", DevCommand )
        void setHasTarget( bool bHasTarget, float32 distance )
        {
            _bHasTarget     = bHasTarget ? SW_TRUE : SW_FALSE;
            _targetDistance = bHasTarget ? distance : 0.0f;
        }
        /** @brief @p name 매크로가 지금 돌고 있으면 true 입니다(`run` 은 토글이라 켜 두는 쪽이 묻는다). */
        bool isRunning( const hashed_string& name ) const { return _runner._running == name; }

        /** @brief `GameMacro::toText` 의 글을 받아 더합니다(같은 이름은 덮음). 정책에 어긋나면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool importText( const string& text );
        /** @brief 빈 이름이 아니면 더하거나 덮습니다. */
        [[nodiscard]] bool store( const GameMacro& macro );

        /** @brief 모든 매크로의 어빌리티 @p fromID 단계를 @p toID 로 바꿉니다. 도는 매크로는 그대로 이어 갑니다. */
        void replaceAbility( const hashed_string& fromID, const hashed_string& toID );

        // 편집: 도는 매크로를 고치면 멈춘다.
        /** @brief 퀵슬롯 전체 번호 @p slot 에 올린 것을 끝 단계로 붙입니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool addStepFromSlot( const hashed_string& name, int32 slot );
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool removeStep( const hashed_string& name, int32 index );
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool moveStep( const hashed_string& name, int32 index, int32 direction );
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool adjustDelay( const hashed_string& name, int32 index, float32 deltaSeconds );
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool toggleMode( const hashed_string& name );
        /** @brief 반복 수를 1 → 2 → 3 → 0(멈출 때까지) 순으로 돌립니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool cycleRepeat( const hashed_string& name );
        /** @brief 단계의 "체력이 이 비율 이하일 때" 조건을 1(끔) → 0.75 → 0.5 → 0.25 순으로 돌립니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool cycleStepHealth( const hashed_string& name, int32 index );
        /** @brief 매크로의 "체력이 이 비율 아래면 중단" 값을 0(끔) → 0.25 → 0.5 순으로 돌립니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool cycleStopHealth( const hashed_string& name );
        /** @brief 단계의 자원 조건(`GameMacroPolicy::_stepAttribute`)을 없음 → 25 → 50 → 75 순으로 돌립니다. 정책에 속성이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Macro", DevCommand )
        bool cycleStepAttribute( const hashed_string& name, int32 index );

        /** @brief 화면이 이 컴포넌트를 약하게 빌리는 출처입니다(`WeakRef`). */
        Subscription::Target<>& getSubscriptionTarget() { return _subscriptionTarget; }

        FUNCTION( Watch = "Macro.Running", Tooltip = "Name of the running macro on target" )
        string describeRunning() const;
        FUNCTION( Watch = "Macro.Actions", Tooltip = "Actions taken by macros on target" )
        int32 countActions() const { return _runner._actionCount; }
        FUNCTION( Watch = "Macro.Text", Tooltip = "Share text of a macro on target" )
        string describeMacro( const hashed_string& name ) const;

    private:
        void       runPendingStep();
        GameMacro* editMacro( const hashed_string& name );

    private:
        PROPERTY( Category = "Macro", DisplayName = "Default Macros" )
        vector<GameMacro> _listDefault{};
        PROPERTY( Category = "Macro", DisplayName = "Policy" )
        GameMacroPolicy _policy{};
        PROPERTY( RuntimeState )
        vector<GameMacro> _listMacro{};
        PROPERTY( RuntimeState )
        GameMacroRunner _runner{};
        PROPERTY( RuntimeState )
        uint8 _bHasTarget : 1;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _targetDistance{ 0.0f };
        PROPERTY( NoSave )
        float32 _pendingSeconds;
        PROPERTY( NoSave )
        Subscription::Target<> _subscriptionTarget; ///< 맨 끝 멤버 — 먼저 닫힌다
    };
} // namespace sw
