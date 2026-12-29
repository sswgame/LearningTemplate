/**
 * @file StrikeState.h
 * @brief 때리는 쪽의 공용 타격 판정입니다. 방향(등 · 위) · 부위 배율, 카운터 창, 부위 파괴 · 절단 · 상처 · 갈무리, 붕괴 뒤 일격 처치를 여기 한 곳에서 정합니다.
 * @details 게이지는 `HealthStateMachine` 의 poise 하나입니다(체간 · 강인도 · 무력화 · 실드 브레이크). 이 형식은 그 게이지에 넣을 피해와 배율만 정하고, 방어 판정
 *          (`DefenseState::resolve`)을 거친 뒤 실제로 깎인 체력을 `record` 로 받습니다. 규칙(`StrikeRules`, `<Strike>`)은 데이터이고 상태는 맞는 쪽마다 하나입니다.
 *          빌린 것: 세키로의 처치 표시(여러 번 처치), 몬스터 헌터의 부위 절단 · 상처, 33 원정대의 "브레이크는 강타만", 로스트아크의 카운터 · 백 어택.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HealthStateMachine;
    class ValidationContext;
    class XMLNode;

    /** @brief 맞은 쪽 기준으로 어디를 때렸는지입니다. 부위(`BodyPartDef`)가 이것으로 골라집니다. */
    ENUM()
    enum class HitZone : uint8
    {
        Front = 0,
        Back, ///< 등 뒤
        High, ///< 위(내려찍기, 머리)
    };

    /** @brief 타격의 종류입니다. 절단은 베기만 합니다. */
    ENUM()
    enum class StrikeType : uint8
    {
        Blunt = 0,
        Slash,
        Pierce,
    };

    /** @brief 부위 하나의 규칙입니다(`<Part name="tail" zone="Back" severHealth="30" carveTable="husk_tail" carveCount="1"/>`). */
    REFLECT()
    struct BodyPartDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required )
        HitZone _zone{ HitZone::Front };
        PROPERTY( Min = 0.0 )
        float32 _damageScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _poiseScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _breakHealth{ 0.0f }; ///< 이만큼 맞으면 부위가 부서진다(0 = 부서지지 않는다)
        PROPERTY( Min = 0.0 )
        float32 _brokenDamageScale{ 1.0f }; ///< 부서진 부위의 추가 배율
        PROPERTY( Min = 0.0 )
        float32 _severHealth{ 0.0f }; ///< 베기로 이만큼 맞으면 잘린다(0 = 잘리지 않는다). 잘린 부위는 다시 맞지 않는다
        PROPERTY( Min = 0.0 )
        float32 _woundHealth{ 0.0f }; ///< 이만큼 맞으면 상처가 난다(0 = 없음). 상처는 강타 한 번에 터지고 다시 나지 않는다
        PROPERTY( Min = 1.0 )
        float32 _woundDamageScale{ 1.0f }; ///< 상처를 강타로 터뜨릴 때의 배율
        PROPERTY()
        hashed_string _woundTable{}; ///< 겨눠 터뜨린 상처의 전리품 표(비면 없음)
        PROPERTY()
        hashed_string _carveTable{}; ///< 갈무리 전리품 표(`LootCatalog`, 비면 갈무리할 수 없다)
        PROPERTY( Min = 0 )
        int32 _carveCount{ 0 };
    };

    /** @brief 타격 규칙입니다(`<Strike>` 하나, 자식은 `<Part>`). 적지 않은 칸은 아무 일도 하지 않는 값입니다. */
    REFLECT()
    struct SW_GAME_API StrikeRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _backDamageScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _backPoiseScale{ 1.0f };
        PROPERTY( Min = 1.0 )
        float32 _brokenDamageScale{ 1.0f }; ///< 게이지가 무너진 동안 받는 피해 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _counterWindow{}; ///< 맞는 쪽의 공격이 닿기 이만큼 앞부터 정면에서 치면 카운터(0 = 없음)
        PROPERTY( Min = 0.0 )
        float32 _counterDamageScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _counterPoiseScale{ 1.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _hitstop{}; ///< 카운터 · 절단 · 처치에 세상을 멈추는 시간
        PROPERTY( Min = 0 )
        int32 _executionMarks{ 0 }; ///< 붕괴한 동안의 일격 처치 횟수. 마지막 것이 죽이고 그 앞은 체력 · 게이지를 채운다(0 = 일격 처치 없음)
        PROPERTY()
        bool _bBreakNeedsHeavy{ false }; ///< 게이지는 1 까지만 깎이고 붕괴는 강타(카운터 포함)가 낸다

        vector<BodyPartDef> _listPart{};

        /** @brief `<Strike>` 를 읽습니다. 깨진 값이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 부위 하나의 상태입니다. */
    REFLECT()
    struct BodyPartState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState, Min = 0 )
        float32 _damage{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _cutDamage{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _carvesLeft{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBroken{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bSevered{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWounded{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWoundSpent{ SW_FALSE };

        bool isBrokenOrSevered() const { return _bBroken == SW_TRUE || _bSevered == SW_TRUE; }
        /** @brief 터뜨릴 상처가 열려 있으면 true 입니다(잘린 부위의 상처는 맞지 않는다). */
        bool isWoundOpen() const { return _bWounded == SW_TRUE && _bSevered == SW_FALSE; }
    };

    /** @brief 맞는 쪽 하나의 타격 상태(부위 · 처치 횟수)입니다. */
    REFLECT()
    class SW_GAME_API StrikeState
    {
    public:
        /** @brief 타격 하나입니다. */
        struct Attack
        {
            float32         _damage{ 0.0f };
            float32         _poiseDamage{ 0.0f };
            HitZone         _zone{ HitZone::Front };
            StrikeType      _type{ StrikeType::Blunt };
            uint8           _bBack{ SW_FALSE };
            uint8           _bCounter{ SW_FALSE }; ///< 카운터 창 안의 정면 타격(`StrikeState::isCounter`)
            uint8           _bHeavy{ SW_FALSE };
            optional<int32> _aimedPart{}; ///< 겨눈 부위(있으면 `_zone` 대신 이 부위가 맞는다)
        };

        /** @brief `StrikeState::plan` 의 결과입니다. */
        struct Result
        {
            float32         _damage{ 0.0f };
            float32         _poiseDamage{ 0.0f };
            optional<int32> _partIndex{}; ///< 맞은 부위(없으면 몸통)
            uint8           _bWoundBurst{ SW_FALSE };
        };

        /** @brief `StrikeState::record` 가 이번 타격으로 새로 생긴 일입니다. */
        struct PartEvent
        {
            uint8 _bBroken{ SW_FALSE };
            uint8 _bSevered{ SW_FALSE };
            uint8 _bWounded{ SW_FALSE };
        };

        REFLECT_BODY();

        /** @brief @p rules 의 부위를 처음 상태로 세웁니다. */
        void reset( const StrikeRules& rules );

        /** @brief 맞는 쪽의 공격이 @p secondsToImpact 뒤 닿을 때 @p bFront 타격이 카운터인지 답합니다. */
        static bool isCounter( const StrikeRules& rules, float32 secondsToImpact, bool bFront );

        /** @brief 타격의 피해 · 게이지 피해를 정합니다(상태는 바꾸지 않는다). */
        Result plan( const StrikeRules& rules, const HealthStateMachine& health, const Attack& attack ) const;
        /** @brief 실제로 깎인 @p healthDamage 를 맞은 부위에 쌓고 새로 생긴 일을 돌려줍니다. */
        PartEvent record( const StrikeRules& rules, const Result& result, const Attack& attack, float32 healthDamage );
        /** @brief 게이지가 무너진 살아 있는 상대를 일격 처치합니다. 남은 표시가 있으면 체력 · 게이지를 채우고, 마지막이면 죽입니다. 처치했으면 true 입니다. */
        bool tryExecute( const StrikeRules& rules, HealthStateMachine& health, const optional<int32>& instigatorID );

        /** @brief @p zone 에서 상처가 열려 있는 첫 부위입니다. */
        optional<int32> findWoundedPart( const StrikeRules& rules, HitZone zone ) const;

        /** @brief @p zone 에 부서졌거나 잘린 부위가 있으면 true 입니다(부위의 모습이 읽는다). */
        bool isZoneBroken( const StrikeRules& rules, HitZone zone ) const;

        /** @brief 갈무리할 수 있는 첫 부위(잘렸거나 @p bDead, 횟수가 남음)입니다. */
        optional<int32> findCarvePart( const StrikeRules& rules, bool bDead ) const;
        /** @brief @p partIndex 의 갈무리 횟수 하나를 씁니다. 표(`BodyPartDef::_carveTable`)를 굴리는 것은 부르는 쪽입니다(전리품은 위층 `Gameplay` 다). */
        void consumeCarve( int32 partIndex );

        /** @brief 부위의 상태입니다(`StrikeRules::_listPart` 와 같은 순서). */
        const vector<BodyPartState>& getParts() const { return _listPart; }

    private:
        PROPERTY( RuntimeState )
        vector<BodyPartState> _listPart{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _executions{ 0 };
    };
} // namespace sw
