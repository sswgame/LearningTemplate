/**
 * @file TweenComponent.h
 * @brief 시퀀스 에셋 없이 소유 오브젝트의 컴포넌트 프로퍼티를 이징으로 바꾸는 트윈(`TweenComponent`)입니다.
 * @details Godot `Tween`(지연 · 반복 · 왕복 · `chain`) 자리입니다. 대상 표기(`<컴포넌트>.<경로>`)와 값 읽기 · 쓰기는 시퀀서 프로퍼티 트랙과 같고
 *          (`Component::readAnimatedValue`), 시간표는 UI 트윈과 같습니다(`TweenTiming`). 시간은 소유 오브젝트의 시계라 일시정지 · 배속 · 시간 정지를 따릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Curve/BlendCurve.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Subscription;

    /** @brief 트윈 하나의 데이터입니다. */
    REFLECT()
    struct SW_API TweenDesc
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Target as <Component>.<property path> on the owner" )
        string _path{};
        PROPERTY( Tooltip = "End value; as many components as the target has" )
        float4 _to{};
        PROPERTY()
        TweenTiming _timing{};
        PROPERTY( Tooltip = "Tweens of a group start together" )
        hashed_string _group{};
        PROPERTY( Tooltip = "Group started when this tween finishes" )
        hashed_string _playOnFinish{};
        PROPERTY( Tooltip = "Starts when play begins" )
        bool _bAutoPlay{ true };
    };

    /** @brief 트윈 하나가 끝날 때 그 데이터를 받습니다. */
    using OnTweenFinishedDelegate = Delegate<void( const TweenDesc& )>;

    /**
     * @class TweenComponent
     * @brief `_listTween` 의 트윈을 돌립니다. 틱은 시간만 밀고, 값은 틱 뒤에 씁니다.
     * @details 시작 값은 지연이 끝난 때의 지금 값입니다. 같은 경로의 트윈을 틀면 앞의 것을 대신합니다. bool · 정수 · 열거는 `Once` 면 끝에서, 반복이면 바퀴 가운데에서 바뀝니다.
     * shortcut: 도는 트윈의 진행은 상태 코덱에 싣지 않아 복원하면 지금 값에서 처음부터 다시 돈다, 세이브 · 되감기 대상에 트윈이 붙으면 싣는다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Tween", Tooltip = "Eases component properties of this object without a sequence asset", Meta = "Icon=Sequence" )
    class SW_API TweenComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit TweenComponent( GameObject& owner );
        ~TweenComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 트윈이 끝날 때마다 알립니다(끝없는 반복은 끝나지 않는다). 구독이 사라지면 풀립니다. */
        [[nodiscard]] Subscription registerFinished( const OnTweenFinishedDelegate& delegate );

        /** @brief 지금 도는(지연 중 포함) 트윈 수입니다. */
        FUNCTION( Watch = "Tween.ActiveCount", Tooltip = "Tweens running or waiting on the target" )
        uint32 getActiveCount() const { return static_cast<uint32>( _listActive.size() ); }

    private:
        friend struct TweenComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 도는 트윈 하나입니다. */
        struct ActiveTween
        {
            TweenDesc     _desc{};
            AnimatedValue _from{};
            float32       _elapsed{ 0.0f };
            bool          _bCaptured{ false }; ///< `_from` 을 읽었다
            bool          _bFinished{ false };
        };

        /** @brief 흐른 시간의 값을 대상에 쓰고 끝난 것을 뺍니다. */
        void applyActive();
        /** @brief `_listTween` 에서 묶음 @p group 을 모두 돌립니다. 튼 수를 반환합니다. 게임 스레드, 틱 밖. */
        uint32 playGroup( const hashed_string& group );
        /** @brief @p desc 를 지금부터 돌립니다. 게임 스레드, 틱 밖. */
        void play( const TweenDesc& desc );

    private:
        PROPERTY( Category = "Tween", Tooltip = "Tweens of this object" )
        vector<TweenDesc> _listTween{};

        PROPERTY( NoSave )
        vector<ActiveTween>                         _listActive{};
        MulticastDelegate<void( const TweenDesc& )> _finishedMulticast;
    };
} // namespace sw
