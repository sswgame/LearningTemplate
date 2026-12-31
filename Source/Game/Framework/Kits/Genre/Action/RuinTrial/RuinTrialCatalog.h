/**
 * @file RuinTrialCatalog.h
 * @brief 폐허 시련(`*.ruintrial.xml`) — 무게별 구르기, 장비, 자세, 적 · 거인, 변신 · 분신 · 상대 정지, 소환, 바닥 메시지 문구입니다.
 * @details 3D 소울라이크 무대의 데이터다. 방어(패리 · 가드)는 `<Defense>`(`DefenseRules`), 체력 · 강인도는 `<Health>`(`HealthRules`), 스태미나는 `<Stamina>`(`RegenGaugeRules`)를 그대로 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 카탈로그에 하나만 있는 원소 가운데 읽은 것의 비트입니다. 읽기가 끝나면 모두(`All`) 있어야 합니다. */
    ENUM( Flags )
    enum class RuinTrialSingleElement : uint32
    {
        None       = 0,
        Boss       = 1u << 0,
        Transform  = 1u << 1,
        Clone      = 1u << 2,
        Immobilize = 1u << 3,
        Summon     = 1u << 4,
        Defense    = 1u << 5,
        Stamina    = 1u << 6,
        All        = Boss | Transform | Clone | Immobilize | Summon | Defense | Stamina
    };

    /** @brief 장비 무게 비율(장비 무게 / 적재 한도)에 따른 구르기입니다. `maxRatio` 가 작은 줄부터 적습니다. */
    REFLECT()
    struct RuinTrialLoadDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _maxRatio{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _rollDistance{ 4.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _rollTime{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _invulnerable{}; ///< 구르기의 무적 시간(0 이면 무적 없음)
        PROPERTY( Min = 0.0 )
        float32 _stamina{ 15.0f };
    };

    /** @brief 장비 한 벌(무기 + 갑옷)입니다. */
    REFLECT()
    struct RuinTrialGearDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _poise{ 15.0f };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 2.5f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _windup{ Duration::fromMilliseconds( 200 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _recovery{ Duration::fromMilliseconds( 300 ) };
        PROPERTY( Min = 0.0 )
        float32 _stamina{ 12.0f };
    };

    /** @brief 자세 하나입니다. `strongAgainst` 종류의 적에게 강인도 피해가 `poiseScale` 배가 됩니다. */
    REFLECT()
    struct RuinTrialStanceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Required )
        hashed_string _strongAgainst{};
        PROPERTY( Min = 0.0 )
        float32 _damageScale{ 1.0f };
        PROPERTY( Min = 1.0 )
        float32 _poiseScale{ 2.0f };
    };

    /** @brief 씬에 놓이는 적 하나입니다(`duelist` 는 일기토 상대, `leader` 가 쓰러지면 둘레 적이 도주, `invader` 는 침입할 때 나타납니다). */
    REFLECT()
    struct RuinTrialFoeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Required )
        hashed_string _type{};
        PROPERTY( Min = 1.0 )
        float32 _health{ 60.0f };
        PROPERTY( Min = 0.0 )
        float32 _poise{ 30.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 15.0f };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 2.0f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _aggroRange{ 8.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _windup{ Duration::fromMilliseconds( 700 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _interval{ Duration::fromSeconds( 2 ) };
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _ash{ 50 }; ///< 쓰러뜨리면 얻는 재(소울)
        PROPERTY()
        bool _bDuelist{ false };
        PROPERTY()
        bool _bLeader{ false };
        PROPERTY()
        bool _bInvader{ false };
        PROPERTY( Name = "attacks" )
        vector<CounterMove> _listAttack{}; ///< 공격 차례(끝나면 처음부터). `None` 은 평범한 공격, 움직임을 적으면 막을 수 없고 그 움직임으로 되받는 위험 공격이다. 비면 모두 평범하다
    };

    /** @brief 거인 한 마리입니다. 강인도가 무너졌거나 등 뒤면 올라탈 수 있습니다. */
    REFLECT()
    struct RuinTrialBossDef
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY( Required )
        hashed_string _type{};
        PROPERTY( Min = 0.0 )
        float32 _damage{ 30.0f };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 3.5f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 2.5f };
        PROPERTY( Min = 0.0 )
        float32 _aggroRange{ 10.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _windup{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _interval{ Duration::fromSeconds( 2 ) };
        PROPERTY()
        float32 _x{ 20.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _ash{ 500 };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _invasionRatio{ 0.5f }; ///< 거인 체력이 이 비율 아래면 침입자가 들어온다
        PROPERTY( Name = "attacks" )
        vector<CounterMove> _listAttack{}; ///< 공격 차례(끝나면 처음부터). `None` 은 평범한 공격, 움직임을 적으면 막을 수 없고 그 움직임으로 되받는 위험 공격이다. 비면 모두 평범하다
        PROPERTY( Name = "Health", Required )
        HealthRules _health{};
    };

    /** @brief 변신 · 분신 · 상대 정지(정신력을 쓰는 술법)입니다. */
    REFLECT()
    struct RuinTrialArtDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _focusCost{ 40.0f };
        PROPERTY( Min = 0.0 )
        float32 _breakDamage{ 60.0f }; ///< 정지: 이만큼 맞으면 풀린다
        PROPERTY( Min = 0.1, Units = s )
        Duration _duration{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0 )
        float32 _damageScale{ 1.5f }; ///< 변신: 주는 피해 배율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _takenScale{ 0.5f }; ///< 변신: 받는 피해 배율
        PROPERTY( Min = 0.0 )
        float32 _damage{ 8.0f }; ///< 분신: 한 번 치는 피해
        PROPERTY( Min = 1 )
        int32 _count{ 2 }; ///< 분신 수
        PROPERTY( Min = 0.1, Units = s )
        Duration _interval{ Duration::fromSeconds( 1 ) };
    };

    /** @brief 소환 표식 하나입니다. 손대면 조력자가 잠시 함께 싸웁니다. */
    REFLECT()
    struct RuinTrialSummonDef
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _interval{ Duration::fromSeconds( 1.5 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _duration{ Duration::fromSeconds( 30 ) };
    };

    /** @brief 바닥 메시지의 문구 조각입니다. 자유 입력은 받지 않고 문구 + 낱말만 고릅니다(다크 소울). */
    REFLECT()
    struct RuinTrialPhraseDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _text{};
    };

    /** @brief 루트 `<RuinTrialCatalog>` 의 속성입니다. */
    REFLECT()
    struct RuinTrialRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0 )
        float32 _playerHealth{ 100.0f };
        PROPERTY( Min = 0.1 )
        float32 _playerSpeed{ 5.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _jumpTime{ Duration::fromMilliseconds( 500 ) }; ///< 뛰어올라 떠 있는 시간
        PROPERTY( Min = 0.0 )
        float32 _jumpHeight{ 1.2f };
        PROPERTY( Min = 0.0 )
        float32 _jumpStamina{ 8.0f };
        PROPERTY( Min = 1.0 )
        float32 _capacity{ 60.0f }; ///< 장비 적재 한도
        PROPERTY( Min = 1.0 )
        float32 _arenaRadius{ 30.0f };
        PROPERTY()
        float32 _stakeX{ 0.0f }; ///< 되살아나는 말뚝(화톳불) 자리
        PROPERTY()
        float32 _stakeZ{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _maxDeaths{ 3 };
        PROPERTY( Min = 0 )
        int32 _revives{ 1 }; ///< 쓰러진 자리에서 일어서는 횟수(세키로 회생)
        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _reviveRatio{ 0.5f };
        PROPERTY( Min = 0 )
        int32 _flasks{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _flaskHeal{ 50.0f };
        PROPERTY( Min = 1.0 )
        float32 _criticalScale{ 2.0f }; ///< 강인도가 무너진 상대에게 주는 치명타 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _guardCounterWindow{ Duration::fromMilliseconds( 700 ) }; ///< 가드로 막은 뒤 반격이 세지는 시간(엘든 링 가드 카운터)
        PROPERTY( Min = 1.0 )
        float32 _guardCounterScale{ 1.8f };
        PROPERTY( Min = 0.1 )
        float32 _mountSpeed{ 9.0f };
        PROPERTY( Min = 0.0 )
        float32 _mountDamageScale{ 1.2f };
        PROPERTY( Min = 1.0 )
        float32 _chargeScale{ 1.5f }; ///< 말을 달리며 친 공격의 배율
        PROPERTY( Min = 0.0 )
        float32 _mountThrowDamage{ 20.0f }; ///< 이보다 큰 한 방을 맞으면 낙마한다
        PROPERTY( Min = 1.0 )
        float32 _climbDamageScale{ 2.5f };
        PROPERTY( Min = 0.0 )
        float32 _climbStamina{ 8.0f }; ///< 매달려 있는 동안 초당 스태미나
        PROPERTY( Min = 0.1, Units = s )
        Duration _shakeInterval{ Duration::fromSeconds( 3 ) };
        PROPERTY( Min = 0.0 )
        float32 _shakeDamage{ 25.0f };
        PROPERTY( Min = 0.0 )
        float32 _focusMax{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _focusPerHit{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _terrifyRadius{ 8.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _terrifyDuration{ Duration::fromSeconds( 3 ) };
        PROPERTY( Min = 0.1 )
        float32 _standoffRange{ 6.0f };
        PROPERTY( Min = 0, Max = 3 )
        int32 _standoffMaxFeints{ 2 };
        PROPERTY( Min = 0.05, Units = s )
        Duration _standoffWindow{ Duration::fromMilliseconds( 350 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _standoffDelay{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 1 )
        int32 _maxMessages{ 3 };
        PROPERTY( Min = 0.5 )
        float32 _interactRange{ 2.5f };
    };

    /**
     * @class RuinTrialCatalog
     * @brief 폐허 시련의 데이터입니다. `<Load>` · `<Gear>` · `<Stance>` · `<Phrase>` · `<Word>` 는 하나 이상, 나머지 단일 원소는 정확히 하나가 있어야 합니다.
     */
    class SW_KIT_API RuinTrialCatalog : public XMLCatalog<RuinTrialCatalog>
    {
        friend class XMLCatalog<RuinTrialCatalog>;

    public:
        SW_PACK_CATALOG_TYPE( ruintrial );

        RuinTrialCatalog();

        const RuinTrialRules&             getRules() const { return _rules; }
        const vector<RuinTrialGearDef>&   getGear() const { return _catalogGear.getAll(); }
        const vector<RuinTrialStanceDef>& getStances() const { return _catalogStance.getAll(); }
        const vector<RuinTrialFoeDef>&    getFoes() const { return _catalogFoe.getAll(); }
        const vector<RuinTrialPhraseDef>& getPhrases() const { return _catalogPhrase.getAll(); }
        const vector<RuinTrialPhraseDef>& getWords() const { return _catalogWord.getAll(); }
        const RuinTrialBossDef&           getBoss() const { return _boss; }
        const RuinTrialArtDef&            getTransform() const { return _transform; }
        const RuinTrialArtDef&            getClone() const { return _clone; }
        const RuinTrialArtDef&            getImmobilize() const { return _immobilize; }
        const RuinTrialSummonDef&         getSummon() const { return _summon; }
        const DefenseRules&               getDefense() const { return _defense; }
        const RegenGaugeRules&            getStamina() const { return _stamina; }
        /** @brief 무게 비율 @p ratio 의 구르기 줄입니다. 어느 줄에도 안 들면 가장 무거운 줄입니다. */
        const RuinTrialLoadDef& findLoad( float32 ratio ) const;

    private:
        static constexpr const utf8* kXMLRootName = "RuinTrialCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadLoad( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadGear( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStance( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadFoe( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPhrase( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadWord( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadBoss( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadTransform( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadClone( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadImmobilize( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSummon( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadDefense( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStamina( const XMLNode& node, ValidationContext& context );

    private:
        RuinTrialRules                  _rules;
        vector<RuinTrialLoadDef>        _listLoad;
        GameCatalog<RuinTrialGearDef>   _catalogGear;
        GameCatalog<RuinTrialStanceDef> _catalogStance;
        GameCatalog<RuinTrialFoeDef>    _catalogFoe;
        GameCatalog<RuinTrialPhraseDef> _catalogPhrase;
        GameCatalog<RuinTrialPhraseDef> _catalogWord;
        RuinTrialBossDef                _boss;
        RuinTrialArtDef                 _transform;
        RuinTrialArtDef                 _clone;
        RuinTrialArtDef                 _immobilize;
        RuinTrialSummonDef              _summon;
        DefenseRules                    _defense;
        RegenGaugeRules                 _stamina;
        RuinTrialSingleElement          _singleMask; ///< 읽은 단일 원소
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, RuinTrialCatalog );
} // namespace sw
