/**
 * @file AbilitySaveState.h
 * @brief 어빌리티 컴포넌트의 런타임 상태(어트리뷰트 base · 걸린 이펙트 · 이펙트 밖 태그 · 실행 중 어빌리티)를 상태 스냅샷에 싣는 바이트 본문을 정의합니다.
 * @details 컴포넌트(`AbilitySystemComponent::serializeState`)가 지금 상태를 이 형식으로 모아 쓰고, 읽을 때는 끝까지 맞은 본문만 한 번에 적용한다.
 *          언리얼 GAS 는 이 일을 게임에 맡기고(이펙트는 남은 시간으로 다시 건다), 유니티는 길이 없다 — 여기서는 프레임워크가 모든 게임에 정적 등록으로 싣는다
 *          (게임마다 적으면 빠뜨린 게임만 불러오기로 체력 · 쿨다운이 회복된다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/ActiveEffectHandle.h"
#include "Game/Framework/Runtime/Gameplay/Ability/EffectDurationPolicy.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 이름 하나와 수 하나입니다(어트리뷰트 base, SetByCaller, 쏜 쪽 어트리뷰트 스냅샷). 리플렉션 구조체 — `AbilitySaveState` 의 상태 칸이 싣는다. */
    REFLECT()
    struct SW_GAME_API SavedAttributeValue
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _attribute{};
        PROPERTY()
        float32 _value{ 0.0f };

        /** @brief 맵 @p mapValue 를 이름 차례의 목록 @p outListValue 로 옮깁니다(비우고 채운다). 해시 맵 순회 순서는 실행마다 달라 같은 상태가 다른 바이트가 된다. */
        static void collectSorted( const unordered_map<hashed_string, float32>& mapValue, vector<SavedAttributeValue>& outListValue );
    };

    /**
     * @brief 이펙트 스펙(`AbilityEffectSpec`)의 저장 칸입니다. 정의는 카탈로그 id 로만 가리킵니다. 걸린 이펙트(`SavedAbilityEffect`)와 날아가는 탄의 짐(아레나 키트)이 함께 싣는다.
     * @details 건 쪽 핸들(`AbilityEffectContext::_instigator`)은 싣지 않는다 — 오브젝트 핸들은 실행마다 새로 나가 다른 실행에서는 엉뚱한 오브젝트를 가리킨다.
     *          그래서 불러온 주기 피해로 쓰러지면 처치자가 없다. 맞힌 자리(`_hit`)도 즉시 이펙트만 쓰므로 싣지 않는다.
     *          스펙에 저장할 칸이 늘면 이 형식과 `capture` · `makeSpec` 만 고친다.
     */
    REFLECT()
    struct SW_GAME_API SavedAbilityEffectSpec
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _effectID{}; ///< 비었으면 빈 스펙이다(정의가 없거나 카탈로그 밖에서 만든 정의)
        PROPERTY( RuntimeState )
        hashed_string _sourceName{}; ///< 건 길(`removeActiveEffectsFromSource` 가 이것으로 지운다)
        PROPERTY( RuntimeState )
        int32 _level{ 1 };
        PROPERTY( RuntimeState )
        vector<SavedAttributeValue> _listSetByCaller{};
        PROPERTY( RuntimeState )
        vector<SavedAttributeValue> _listSourceAttribute{};
        PROPERTY( RuntimeState )
        vector<TagID> _listDynamicGrantedTag{};

        /** @brief 스펙 @p spec 의 저장 칸을 모읍니다. 맵은 이름 차례로 놓는다(`SavedAttributeValue::collectSorted`). */
        static SavedAbilityEffectSpec capture( const AbilityEffectSpec& spec );
        /** @brief 정의 @p pDef(이 칸의 `_effectID` 로 찾은 것)와 이 칸으로 스펙을 세웁니다. 건 쪽 핸들 · 맞힌 자리는 비어 있습니다. */
        AbilityEffectSpec makeSpec( shared_ptr<const AbilityEffectDef> pDef ) const;
        /** @brief 빈 이름(SetByCaller · 쏜 쪽 값)이 없으면 true 입니다. 빈 정의 id 는 부르는 쪽이 본다(탄의 짐은 빈 스펙을 싣는다). */
        bool hasNamedValues() const;

        SW_DECLARE_REFLECTED_STATE_IO()
    };

    /** @brief 걸린 지속 · 무한 이펙트 하나입니다. 스펙 칸(`_spec`)에 걸린 동안의 값(스택 · 남은 시간 · 주기 · 모디파이어)을 더한다. */
    REFLECT()
    struct SW_GAME_API SavedAbilityEffect
    {
        REFLECT_BODY();

        PROPERTY()
        SavedAbilityEffectSpec _spec{};
        PROPERTY( Min = 1 )
        int32 _stackCount{ 1 };
        PROPERTY( Units = s )
        Duration _duration{};
        PROPERTY( Min = 0 )
        float32 _remainingTime{ 0.0f }; ///< 위 한도(`_duration`)는 `applySaveState` 가 본다
        PROPERTY( Min = 0 )
        float32 _periodTimer{ 0.0f }; ///< 위 한도(정의의 주기)는 `applySaveState` 가 본다
        PROPERTY( Min = 0 )
        float32 _startTime{ 0.0f };
        PROPERTY()
        vector<EvaluatedModifier> _listModifier{}; ///< 적용 순간 계산해 둔 모디파이어(활성 이펙트가 든 값 그대로)
        PROPERTY()
        hashed_string _sourceAbility{}; ///< 자기에게 건 어빌리티(`AbilityEffectContext::_sourceAbility`)
    };

    /** @brief 부여된 어빌리티 하나의 레벨입니다(이펙트가 준 것은 이펙트가 다시 주므로 싣지 않는다). */
    REFLECT()
    struct SW_GAME_API SavedGrantedAbility
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _abilityID{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLearned{ SW_FALSE }; ///< `learnAbility` 로 줬다 — 불러올 때 없으면 주고, 세이브에 없는 배운 것은 거둔다
    };

    /** @brief 이펙트 · 실행 중 어빌리티가 주지 않은 태그 하나와 그 개수입니다(어빌리티 세트의 태그, `State.Dead`, 치트). 태그는 표 철자로 싣는다(`StateIO::declaredName`). */
    REFLECT()
    struct SW_GAME_API SavedAbilityTag
    {
        REFLECT_BODY();

        PROPERTY()
        TagID _tag{};
        PROPERTY( Min = 1 )
        int32 _count{ 0 };
    };

    /**
     * @brief 실행 중이던 어빌리티 하나입니다. 부여된 어빌리티를 카탈로그 id 로 찾아 같은 단계로 다시 세운다(`Ability::resumeActivation`).
     * @details 진행은 어빌리티마다 모양이 달라(작업 목록 · 구현의 칸) 그 어빌리티의 `serializeActivation` 이 쓴 바이트 그대로 싣는다. 리플렉션 구조체 — `AbilitySaveState` 의 상태 칸이 싣는다.
     */
    REFLECT()
    struct SW_GAME_API SavedActiveAbility
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _abilityID{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bInputPressed{ SW_FALSE };
        PROPERTY()
        vector<uint8> _activationBytes{};
    };

    /**
     * @brief 어빌리티 컴포넌트 하나의 상태 본문입니다.
     * @details 어빌리티 세트(`_abilitySetID`)가 주는 것은 플레이 시작에 다시 준다. 레벨과 배운 것(`learnAbility`)은 `_listAbility` 가 싣는다.
     *          실행 중이던 어빌리티는 세이브 · 키 모두 이어 간다(`_listActiveAbility`). 그 발동이 건 이펙트 · 쿨다운은 이미 이어 가므로 발동만 끊으면
     *          막기 태그와 끝날 때의 일 없이 이펙트만 남는 반쪽 상태가 된다. 언리얼 GAS 도 클라이언트가 서버의 발동을 `ActivateAbility` 로 다시 돌려 세운다.
     *          칸은 리플렉션 상태 칸(`StateIO::reflected` — 안쪽 구조체까지, 실수의 유한은 아카이브가 · 개수 하한은 칸의 `PROPERTY( Min )` 이 본다)이다.
     *          빈 이름은 읽기 검사(`validateRead`)가 거절한다.
     */
    REFLECT( ReadValidate = validateRead )
    struct SW_GAME_API AbilitySaveState
    {
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "ABIL", 2 }; ///< 2: 어빌리티 레벨 · 배운 어빌리티 · 이펙트를 건 어빌리티를 싣는다. 옛 판은 읽지 않는다

        PROPERTY( RuntimeState, Min = 0 )
        float32 _time{ 0.0f };
        PROPERTY( RuntimeState )
        vector<SavedAttributeValue> _listBaseValue{}; ///< 붙인 세트 순서
        PROPERTY( RuntimeState )
        vector<SavedAbilityEffect> _listEffect{}; ///< 적용 순서
        PROPERTY( RuntimeState )
        vector<SavedAbilityTag> _listLooseTag{};
        PROPERTY( RuntimeState )
        vector<SavedActiveAbility> _listActiveAbility{}; ///< 스펙 순서
        PROPERTY( RuntimeState )
        vector<SavedGrantedAbility> _listAbility{}; ///< 스펙 순서

        void serializeState( StateIO& io );
        /** @brief 읽기 검사입니다(어트리뷰트 · 이펙트 · 모디파이어 · 태그 · 어빌리티의 빈 이름). */
        void validateRead( ValidationContext& context ) const;
    };
} // namespace sw
