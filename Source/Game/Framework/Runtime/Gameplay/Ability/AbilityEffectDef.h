/**
 * @file AbilityEffectDef.h
 * @brief 게임플레이 이펙트입니다. 정의(데이터), 스펙(적용 한 번의 인스턴스), 실행 계산을 담습니다(언리얼의 `UGameplayEffect`, `FGameplayEffectSpec` 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Ability/ActiveEffectHandle.h"
#include "Game/Framework/Runtime/Gameplay/Ability/EffectDurationPolicy.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;
    class IAbilityEffectExecution;
    class StateIO;

    /**
     * @brief 레벨에 따라 커지는 수입니다. 레벨별 표(`_listValue`)가 있으면 그 값이고, 없으면 `base + perLevel × (level - 1)` 입니다.
     * @details 언리얼 `FScalableFloat` 자리다. 직선으로 적을 수 없는 성장은 표(커브 테이블 대신 레벨 1 부터의 값 목록)로 적는다.
     */
    struct ScalableFloat
    {
        float32         _baseValue{ 0.0f }; ///< 레벨 1 의 값
        float32         _perLevel{ 0.0f };  ///< 레벨이 하나 오를 때 더할 값
        vector<float32> _listValue{};       ///< [n-1] 이 레벨 n 의 값. 표보다 높은 레벨은 마지막 값

        /** @brief @p level 에서의 값입니다. 1 보다 작은 레벨은 1 로 취급합니다. */
        float32 compute( int32 level ) const
        {
            const int32 clampedLevel = level < 1 ? 1 : level;
            if ( _listValue.empty() == false )
                return _listValue[static_cast<size_t>( clampedLevel ) < _listValue.size() ? static_cast<size_t>( clampedLevel ) - 1 : _listValue.size() - 1];
            return _baseValue + _perLevel * static_cast<float32>( clampedLevel - 1 );
        }
    };

    // ------------------------------------------------------------------------------
    // 1) 모디파이어. 어트리뷰트 하나를 어떻게 바꿀지 정한다(언리얼의 `FGameplayModifierInfo` 에 해당)
    // ------------------------------------------------------------------------------
    /**
     * @brief 이펙트가 어트리뷰트 하나에 거는 변경입니다.
     * @details 크기는 `_magnitudeSource` 가 정한다.
     *          - `ScalableFloat`: `_scalableMagnitude.compute( 레벨 )`
     *          - `AttributeBased`: `(어트리뷰트 + _preMultiplyAdditive) × _coefficient + _postMultiplyAdditive`. 언리얼 `FAttributeBasedFloat` 의 식과 같다.
     *            `_bFromSource` 가 켜져 있으면 쏜 쪽 어트리뷰트(스펙을 만든 순간의 값)를 읽고, 아니면 맞는 쪽 어트리뷰트(적용하는 순간의 값)를 읽는다.
     *          - `SetByCaller`: 스펙에 코드가 넣은 수(`_setByCallerName`). 없으면 0 이고 경고를 남긴다.
     */
    struct AbilityEffectModifier
    {
        hashed_string         _attribute{};                  ///< 바꿀 어트리뷰트
        ScalableFloat         _scalableMagnitude{};          ///< `ScalableFloat` 일 때의 크기
        hashed_string         _backingAttribute{};           ///< `AttributeBased` 일 때 읽을 어트리뷰트
        float32               _coefficient{ 1.0f };          ///< `AttributeBased` 에서 곱하는 계수
        float32               _preMultiplyAdditive{ 0.0f };  ///< `AttributeBased` 에서 곱하기 전에 더하는 값
        float32               _postMultiplyAdditive{ 0.0f }; ///< `AttributeBased` 에서 곱한 뒤에 더하는 값
        hashed_string         _setByCallerName{};            ///< `SetByCaller` 일 때의 이름
        uint8                 _bFromSource{ SW_TRUE };       ///< `AttributeBased` 가 쏜 쪽을 읽는지 여부(아니면 맞는 쪽)
        AttributeModOp        _op{ AttributeModOp::Add };    ///< 바꾸는 방식
        EffectMagnitudeSource _magnitudeSource{ EffectMagnitudeSource::ScalableFloat };
    };

    /**
     * @brief 크기까지 계산을 마친 변경 하나입니다. 실행 계산(`IAbilityEffectExecution`)의 출력이고, 활성 이펙트가 보관하는 값이기도 합니다.
     * @details 걸린 이펙트는 적용 순간의 이 값을 그대로 세이브에 싣는다(스냅샷이라 다시 계산하지 않는다 — `SavedAbilityEffect::_listModifier`).
     */
    REFLECT()
    struct SW_GAME_API EvaluatedModifier
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _attribute{};
        PROPERTY()
        AttributeModOp _op{ AttributeModOp::Add };
        PROPERTY()
        float32 _magnitude{ 0.0f }; ///< 스택 하나의 크기

        /** @brief 나누기 분모가 이보다 0 에 가까우면 나누지 않습니다(0 나누기 · 폭주 방지 — 즉시 실행과 지속 집계가 같은 문턱을 쓴다). */
        static constexpr float32 kMinDenominator = MathUtil::kLooseEpsilon;

        /** @brief 즉시 실행 한 번이 base @p baseValue 에 쓰는 값입니다(스택 @p stackScale 만큼). 이 변경 하나만 집계한 값이라 지속 집계와 같은 식이다. */
        float32 applyToBase( float32 baseValue, float32 stackScale ) const;
    };

    /** @brief 변경 여럿의 집계입니다(언리얼의 `FAggregatorModChannel` 에 해당). 연산별 식은 `accumulate` 한 곳에 있다. */
    struct SW_GAME_API AttributeAggregation
    {
        float32 _additive{ 0.0f };
        float32 _multiplyBonus{ 0.0f };
        float32 _divideBonus{ 0.0f };
        float32 _overrideValue{ 0.0f };
        bool    _bHasOverride{ false };

        /** @brief 변경 하나를 스택 @p stackScale 만큼 집계에 반영합니다. */
        void accumulate( const EvaluatedModifier& modifier, float32 stackScale );
        /** @brief base 에 집계를 적용한 값입니다(언리얼의 `FAggregatorModChannel::EvaluateWithBase` 에 해당). */
        float32 evaluate( float32 baseValue ) const;
    };

    /** @brief 끝 효과(`AbilityEndEffect`)가 걸리는 끝입니다. */
    ENUM()
    enum class EffectEndReason : uint8
    {
        Expired = 0, ///< 지속 시간이 끝났다
        Removed,     ///< 지웠다(핸들 · 태그 · 출처 · 어빌리티를 거둠)
    };

    /**
     * @brief 이펙트가 끝나면 같은 대상에게 거는 이펙트 하나입니다(언리얼 GAS 의 `ExpirationEffects` · 제거 이벤트 자리). XML `<OnEnd id reason when/>`.
     * @details 원래 스펙의 컨텍스트 · 레벨 · SetByCaller · 쏜 쪽 스냅샷을 이어받는다. 상태 되살림 · 리셋 · 소멸 · 모듈 내림으로 걷을 때는 걸지 않는다.
     */
    struct AbilityEndEffect
    {
        hashed_string   _effectID{}; ///< 걸 이펙트의 카탈로그 id
        ConditionExpr   _when{};     ///< 끝나는 순간의 조건. 비면 늘 건다. `tag()` 는 대상의 어빌리티 태그를 본다
        EffectEndReason _reason{ EffectEndReason::Expired };
    };

    // ------------------------------------------------------------------------------
    // 2) 정의. 데이터입니다(언리얼의 `UGameplayEffect` 에 해당). 스펙이 공유 포인터로 참조한다
    // ------------------------------------------------------------------------------
    /**
     * @brief 이펙트 하나의 정의입니다. 만든 뒤에는 바꾸지 않습니다. 스펙과 활성 이펙트가 `shared_ptr<const ...>` 로 함께 씁니다.
     * @details 태그는 다섯 가지이고, 언리얼과 뜻이 같다.
     *          - `_assetTags`: 이 이펙트 자체를 설명한다("Effect.Damage.Fire"). `removeActiveEffectsWithTags` 가 이 태그로 대상을 고른다.
     *          - `_grantedTags`: 걸려 있는 동안 대상에게 붙는다("State.Burning", 쿨다운이면 "Cooldown.Fireball").
     *          - `_applicationRequiredTags`: 대상이 이 태그를 모두 가져야 적용된다.
     *          - `_applicationBlockedTags`: 대상이 이 태그를 하나라도 가지면 걸리지 않는다(면역).
     *          - `_removeEffectsWithTags`: 걸리는 순간 대상의 활성 이펙트 중 에셋 태그나 부여 태그가 이 태그와 일치하는 것을 지운다(정화).
     *          `_cueTags` 는 연출에 쓴다(`AbilityCueEvent`).
     *          `_ongoingRequiredTags` 는 걸린 동안의 조건이다(언리얼 `OngoingTagRequirements`). 대상이 이 태그를 모두 갖지 못하는 동안 이펙트는
     *          남아 있되 멈춘다 — 모디파이어 · 부여 태그 · 부여 어빌리티 · 주기 실행이 빠지고 시간은 흐른다. 태그가 돌아오면 다시 든다.
     *          `_listGrantedAbility` 는 걸린 동안 대상에게 주는 어빌리티의 카탈로그 id 다(장비가 스킬을 준다, 언리얼 `GrantedAbilities`).
     */
    struct SW_GAME_API AbilityEffectDef
    {
        hashed_string                                     _id{}; ///< 카탈로그 id("GE_Fireball_Damage")
        EffectDurationPolicy                              _durationPolicy{ EffectDurationPolicy::Instant };
        ScalableFloat                                     _duration{};                               ///< `HasDuration` 의 길이(턴제는 턴 수). 레벨 직선이라 float 크기다(GAS `DurationMagnitude` 도 float 크기)
        Duration                                          _period{ Duration::zero() };               ///< 0 보다 크면 그 주기마다 모디파이어를 즉시 이펙트처럼 실행한다(도트 대미지, 리젠)
        uint8                                             _bExecutePeriodicOnApplication{ SW_TRUE }; ///< 주기 이펙트가 걸리는 순간 한 번 실행할지 여부
        EffectStackingPolicy                              _stackingPolicy{ EffectStackingPolicy::None };
        EffectStackExpirationPolicy                       _stackExpirationPolicy{ EffectStackExpirationPolicy::ClearEntireStack };
        uint8                                             _bRefreshDurationOnStack{ SW_TRUE }; ///< 스택이 늘 때 남은 시간을 다시 채울지 여부
        int32                                             _stackLimit{ 1 };                    ///< `AggregateByTarget` 의 스택 상한(1 이상)
        vector<AbilityEffectModifier>                     _listModifier{};
        vector<shared_ptr<const IAbilityEffectExecution>> _listExecution{}; ///< 즉시 실행과 주기 실행에서만 돈다(언리얼과 같음)
        TagContainer                                      _assetTags{};
        TagContainer                                      _grantedTags{};
        TagContainer                                      _applicationRequiredTags{};
        TagContainer                                      _applicationBlockedTags{};
        TagContainer                                      _removeEffectsWithTags{};
        TagContainer                                      _cueTags{};
        TagContainer                                      _ongoingRequiredTags{};
        vector<hashed_string>                             _listGrantedAbility{}; ///< 걸린 동안 주는 어빌리티 id(지속 · 무한 이펙트만)
        vector<AbilityEndEffect>                          _listEndEffect{};      ///< 끝나면 거는 이펙트(지속 · 무한 이펙트만). 순환은 로드 오류다

        /** @brief 주기 이펙트이면 true 입니다. 즉시 이펙트는 주기를 갖지 않습니다. */
        bool isPeriodic() const { return _period > Duration::zero() && _durationPolicy != EffectDurationPolicy::Instant; }
    };

    // ------------------------------------------------------------------------------
    // 3) 컨텍스트와 스펙. 적용 한 번에 해당한다(언리얼의 `FGameplayEffectContext`, `FGameplayEffectSpec`)
    // ------------------------------------------------------------------------------
    /**
     * @brief 누가 무엇으로 걸었는지 담습니다. 핸들이므로 프레임을 넘겨서 보관해도 안전합니다.
     * @details 맞힌 자리(`_hit` — 바디 · 방향 · 충격량)는 언리얼 `FGameplayEffectContext` 의 HitResult 자리다. 이 이펙트로 쓰러지면 래그돌 · 절단에 보낼 치명 신호가 이 값을 쓴다.
     *          보관해도 안전하도록 `_hit._pInstigator` 는 비워 두고, 쓸 때 `_instigator` 로 다시 찾는다(`AbilityEffectSpec::setHit`).
     */
    struct AbilityEffectContext
    {
        GameObjectHandle _instigator{};                ///< 건 쪽(어빌리티의 주인)
        GameObjectHandle _effectCauser{};              ///< 실제로 맞힌 것(투사체, 함정). 알 수 없으면 건 쪽과 같다
        HitInfo          _hit{};                       ///< 맞힌 자리. `_bHasHit` 가 SW_FALSE 면 뜻이 없다
        uint8            _bHasHit{ SW_FALSE };         ///< 맞힌 자리가 있는지(근접 · 탄의 피해). 주기 피해 · 비용은 없다
        uint8            _bTransientOwner{ SW_FALSE }; ///< 건 쪽이 이어지지 않는 일(진행 중 상호작용)이고 끝날 때 스스로 지운다 — 상태 스냅샷에 싣지 않는다(실으면 지울 주인이 없다)
        uint8            _arrReserved[2]{};
        /** @brief 건 길의 이름입니다(디버거 표시 — 효과 영역 `volume:<오브젝트>` · 상호작용 `interaction:<id>` · 장치). 비면 어빌리티 · 코드가 건 것이다. 판정에 쓰지 않는다. */
        hashed_string _sourceName{};
        /** @brief 주인이 자기에게 건 이펙트를 만든 어빌리티의 id 입니다(`Ability::makeOutgoingSpec`). 그 어빌리티의 레벨이 바뀌면 이펙트 레벨이 따라가고, 거두면 끝없는 이펙트를 뗍니다. */
        hashed_string _sourceAbility{};
    };

    /** @brief 이펙트 기록 한 줄의 종류입니다(Ability 디버거의 적용 · 거부 · 제거 원인). */
    ENUM()
    enum class AbilityEffectLogType : uint8
    {
        Applied = 0,        ///< 걸렸다(즉시 이펙트 포함)
        RejectedMissingTag, ///< 대상이 적용 필수 태그(`_applicationRequiredTags`)를 갖지 않았다
        RejectedBlockedTag, ///< 대상이 적용 차단 태그(`_applicationBlockedTags`)를 가졌다
        RemovedExpired,     ///< 지속 시간이 끝났다(스택 하나씩 줄어드는 정책의 마지막 스택 포함)
        RemovedByTag,       ///< 태그로 지웠다(다른 이펙트의 `_removeEffectsWithTags` · 코드)
        RemovedExplicitly,  ///< 핸들로 지웠다(영역 이탈 · 상호작용 끝 · 코드)
        RemovedUnloaded,    ///< 실행 계산을 담은 모듈을 내렸다
    };

    /**
     * @brief 이펙트를 한 번 적용하는 데이터입니다. 정의, 레벨, 컨텍스트, 코드가 넣은 수, 쏜 쪽 어트리뷰트 스냅샷을 담습니다.
     * @details `AbilitySystemComponent::makeOutgoingSpec` 이 만든다. 이때 쏜 쪽 어트리뷰트를 통째로 저장해 두므로(`_mapSourceAttribute`),
     *          투사체가 날아가는 동안 쏜 쪽이 죽거나 사라져도 피해 공식은 쏜 순간의 공격력을 쓴다(언리얼의 Source 캡처와 스냅샷에 해당).
     *          값 타입이므로 복사해서 여러 대상에 적용해도 된다.
     */
    struct SW_GAME_API AbilityEffectSpec
    {
        shared_ptr<const AbilityEffectDef>    _pDef{};
        AbilityEffectContext                  _context{};
        unordered_map<hashed_string, float32> _mapSetByCaller{};     ///< 코드가 이름으로 넣은 수
        unordered_map<hashed_string, float32> _mapSourceAttribute{}; ///< 만든 순간의 쏜 쪽 어트리뷰트(current)
        TagContainer                          _dynamicGrantedTags{}; ///< 정의의 부여 태그에 더할 태그(이 스펙에만 적용)
        int32                                 _level{ 1 };
        Duration                              _durationOverride{ Duration::zero() }; ///< 0 보다 크면 `HasDuration` 의 길이를 이 값으로(만든 주문의 시간)

        /** @brief 정의가 있으면 true 입니다. */
        bool isValid() const { return _pDef != nullptr; }
        /** @brief 이 스펙이 걸려 있을 시간입니다. `HasDuration` 이 아니면 0 입니다. */
        Duration computeDuration() const;
        /** @brief SetByCaller 수를 넣습니다. 같은 이름이 있으면 덮어씁니다. */
        void setSetByCallerMagnitude( const hashed_string& name, float32 magnitude ) { _mapSetByCaller.insert_or_assign( name, magnitude ); }
        /** @brief 맞힌 자리를 싣습니다(근접 · 탄이 맞은 순간). 때린 쪽 포인터는 버리고 컨텍스트의 핸들을 쓴다. */
        void setHit( const HitInfo& hit )
        {
            _context._hit              = hit;
            _context._hit._pInstigator = nullptr;
            _context._bHasHit          = SW_TRUE;
        }
        /** @brief SetByCaller 수를 찾습니다. 넣지 않은 이름이면 비어 있습니다(부르는 쪽이 없음을 정한다). */
        [[nodiscard]] optional<float32> getSetByCallerMagnitude( const hashed_string& name ) const;
        /** @brief 쏜 쪽 어트리뷰트 스냅샷을 찾습니다. 없으면 false 를 반환하고 @p outValue 는 바뀌지 않습니다. */
        [[nodiscard]] bool tryGetSourceAttribute( const hashed_string& name, float32& outValue ) const;
    };

    // ------------------------------------------------------------------------------
    // 4) 실행 계산. 여러 어트리뷰트를 읽어 결과를 내는 공식입니다(언리얼의 `UGameplayEffectExecutionCalculation` 에 해당)
    // ------------------------------------------------------------------------------
    /** @brief 실행 계산이 읽는 입력입니다. 스펙(쏜 쪽 스냅샷 포함)과 맞는 쪽 컴포넌트가 들어 있습니다. */
    struct AbilityEffectExecutionParams
    {
        const AbilityEffectSpec*      _pSpec{ nullptr };
        const AbilitySystemComponent* _pTarget{ nullptr };
        int32                         _stackCount{ 1 };
    };

    /**
     * @class IAbilityEffectExecution
     * @brief 즉시 이펙트나 주기 이펙트가 실행될 때 도는 공식입니다. 결과는 base 에 쓸 모디파이어 목록입니다.
     * @details 상태를 갖지 않으므로 여러 정의가 인스턴스 하나를 함께 쓴다(`shared_ptr<const ...>`). 데이터에서 매개변수를 받는 공식은
     *          카탈로그가 만들 때 매개변수를 넣는다(`DamageExecution` 의 SetByCaller 이름과 계수).
     */
    REFLECT( Abstract )
    class SW_GAME_API IAbilityEffectExecution
    {
    public:
        REFLECT_BODY();

        IAbilityEffectExecution()          = default;
        virtual ~IAbilityEffectExecution() = default;

        /** @brief 동적 리플렉션 타입입니다. 파생 클래스는 `REFLECT( Abstract )` 를 붙이고 자기 `StaticType()` 을 반환하도록 재정의합니다(모듈을 내릴 때 타입의 모듈 이름으로 고른다). */
        virtual const TypeInfo* getTypeInfo() const;

        IAbilityEffectExecution( const IAbilityEffectExecution& )            = delete;
        IAbilityEffectExecution& operator=( const IAbilityEffectExecution& ) = delete;

        /** @brief 공식을 돌려 base 에 쓸 변경을 @p outListModifier 에 추가합니다. 크기는 스택 하나에 해당하는 양이고, 호출하는 쪽이 스택 수를 곱합니다. */
        virtual void execute( const AbilityEffectExecutionParams& params, vector<EvaluatedModifier>& outListModifier ) const = 0;
    };

    /**
     * @class DamageExecution
     * @brief 기본 피해 공식입니다. `원피해 × 100 ÷ (100 + 방어)` 를 맞는 쪽의 `IncomingDamage` 에 더합니다.
     * @details 원피해는 `SetByCaller( _damageName )` + `쏜 쪽 공격력 × _attackPowerCoefficient` + `_baseDamage` 이다. 방어는 맞는 쪽의
     *          `Armor`(current)이고, 음수이면 0 으로 본다. 결과가 0 이하이면 아무것도 내지 않는다. 어트리뷰트 이름은 `CombatAttributeSet` 의 것을 쓴다.
     *          다른 어트리뷰트 이름으로 같은 공식을 쓰려면 이 클래스를 참고해서 클래스를 하나 더 만든다.
     */
    REFLECT( Abstract )
    class SW_GAME_API DamageExecution final : public IAbilityEffectExecution
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 부르는 쪽이 원피해를 넣는 SetByCaller 이름의 기본값입니다. 이펙트 데이터의 `setByCaller` 가 같은 이름을 적는다. */
        static constexpr utf8 kDamageName[] = "Damage";

        DamageExecution();

        void execute( const AbilityEffectExecutionParams& params, vector<EvaluatedModifier>& outListModifier ) const override;

        /** @brief 공식의 매개변수를 정합니다. 카탈로그 XML 의 `<Execution class="Damage" setByCaller="Damage" attackPowerCoefficient="1" base="0"/>` 가 이 값을 채웁니다. */
        void setParameters( const hashed_string& damageName, float32 attackPowerCoefficient, float32 baseDamage );

    private:
        hashed_string _damageName;
        float32       _attackPowerCoefficient;
        float32       _baseDamage;
    };

    // ------------------------------------------------------------------------------
    // 5) 활성 이펙트. 대상에 걸려 있는 지속 이펙트나 무한 이펙트 하나입니다(언리얼의 `FActiveGameplayEffect` 에 해당)
    // ------------------------------------------------------------------------------
    /**
     * @brief 대상에 걸려 있는 이펙트 하나입니다. `AbilitySystemComponent` 가 보관하고 시간을 진행합니다.
     * @details 지속 모디파이어는 적용된 순간 크기를 계산해 `_listEvaluatedModifier` 에 저장한다(스냅샷). 현재값은 이 목록에 스택 수를 곱해 집계한다.
     */
    struct ActiveEffect
    {
        ActiveEffectHandle        _handle{};
        AbilityEffectSpec         _spec{};
        vector<EvaluatedModifier> _listEvaluatedModifier{};
        TagContainer              _grantedTags{};       ///< 실제로 대상에 붙인 태그(정의의 태그와 스펙의 동적 태그)
        Duration                  _duration{};          ///< 걸려 있을 시간(무한이면 0). `_remaining` 을 이 길이로 건다
        Countdown                 _remaining{};         ///< 남은 시간(무한이면 의미 없음)
        float32                   _periodTimer{ 0.0f }; ///< 다음 주기 실행까지 남은 시간
        float32                   _startTime{ 0.0f };   ///< 적용된 순간의 컴포넌트 시각
        int32                     _stackCount{ 1 };
        vector<AbilitySpecHandle> _listGrantedAbilityHandle{}; ///< 이 이펙트가 준 어빌리티(멈추거나 해제되면 거둔다)
        uint8                     _bPendingRemove{ SW_FALSE }; ///< 지우는 중이다. 알리는 도중에 다시 지우지 않는다
        uint8                     _bInhibited{ SW_FALSE };     ///< 걸린 동안의 태그 조건(`_ongoingRequiredTags`)을 못 맞춰 멈춰 있다

        /** @brief `_grantedTags` 를 `_spec` 에서 채웁니다(정의의 부여 태그와 스펙의 동적 태그). 새로 거는 길과 불러오는 길이 함께 씁니다. */
        void assignGrantedTags();
    };
} // namespace sw
