/**
 * @file MetroidvaniaCatalog.h
 * @brief 메트로배니아와 2D 소울라이크의 데이터입니다. 능력(몸 설정 바꾸기), 지역 지도(가격), 세이브와 빠른 이동 지점, 줍는 것,
 *        적(통화, 전리품, 보스 플래그), 규칙(회복 물약, 스태미나, 체력, 패리 창, 반격 배율)을 담습니다. 부적은 공통 `ItemCatalog` 아이템의 조각(`MetroidvaniaCharmFragment`)이다.
 * @details 할로우 나이트, 블라스퍼머스 2, 더 라스트 페이스, 어스블레이드, 게슈탈트가 같은 테이블을 쓴다. 방, 연결, 잠금은 기반 `AreaGraph` 의 XML 이 가지고,
 *          여기에서는 그 위에 얹는 장르 규칙만 읽는다. 정의 구조체는 리플렉션 스키마다 — 기본값은 초기값, 범위는 `PROPERTY( Min · Max )`, 필수는 `Required` 이고
 *          `XMLFields::readProperties` 가 읽는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternDef.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct ItemDef;

    /**
     * @brief 능력 하나입니다(대시, 2단 점프, 벽 점프, 갈고리 등).
     * @details `_motor` 는 기반 `PlatformerSettings` 를 바꾸는 값이다. 이름은 필드 이름에서 `_` 를 뺀 것이고(`extraJumpCount`, `airDashCount`, `runSpeed` 등),
     *          수치는 더하고, 켜고 끄는 항목(`wallJump`, `dash`)은 0이 아니면 켠다. 능력을 얻으면 `_flag` 가 `GameFlags` 에 켜지고, `AreaGraph` 잠금 조건식이 그 플래그를 읽는다.
     */
    REFLECT()
    struct MetroidvaniaAbilityDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        FlagName  _flag{}; ///< 얻으면 켜는 플래그(다른 키트의 같은 id 와 겹치지 않게 `ability.<id>` 처럼 적는다)
        StatBlock _motor{};
    };

    /**
     * @brief 부적(문양)의 아이템 조각입니다(`<Item id="edge" name="Keen Edge"><Stats damage="5"/><MetroidvaniaCharm cost="2"/></Item>`, 공통 `ItemCatalog`).
     * @details 이름과 끼고 있는 동안 더하는 능력치는 아이템의 `_name` · `_stats` 를 쓰고, 조각에는 낄 때 쓰는 슬롯 수만 둔다(언리얼 Lyra 아이템 조각 자리).
     */
    REFLECT()
    struct MetroidvaniaCharmFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "MetroidvaniaCharm";

        PROPERTY( Min = 0 )
        int32 _cost{ 1 };
        PROPERTY()
        bool _bCompass{ false }; ///< 끼고 있고 그 지역 지도를 샀으면 HUD 가 지금 방을 보인다(할로우 나이트의 나침반)
    };

    /** @brief 문장 하나입니다(실크송의 Crest). 휘두르기의 세기 · 거리 · 간격과 공중 집중, 쓰는 도구를 바꿉니다. 첫 문장으로 판을 시작하고 쉬는 곳에서 갈아 낍니다. */
    REFLECT()
    struct MetroidvaniaCrestDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.1 )
        float32 _damageScale{ 1.0f };
        PROPERTY( Min = 0.1 )
        float32 _reachScale{ 1.0f };
        PROPERTY( Min = 0.1 )
        float32 _intervalScale{ 1.0f };
        PROPERTY()
        bool _bAirFocus{ false }; ///< 공중에서도 집중 회복을 한다(그동안 떠 있는다)
        PROPERTY()
        hashed_string _tool{}; ///< 이 문장이 쓰는 `<Tool>`(비어 있으면 도구 없음)
    };

    /** @brief 던지는 도구 하나입니다. 바라보는 쪽으로 날아가 적이나 벽에 닿고, 남은 수는 쉬거나 되살아나면 찹니다. */
    REFLECT()
    struct MetroidvaniaToolDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _damage{ 20.0f };
        PROPERTY( Min = 0.1, Units = m )
        float32 _range{ 6.0f };
        PROPERTY( Min = 1 )
        int32 _ammo{ 3 };
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _speed{ 14.0f };
        PROPERTY( Min = 0.0 )
        float32 _gravity{ 0.0f }; ///< 아래 가속(m/s²)
        PROPERTY( Name = "returns" )
        bool _bReturns{ false }; ///< 사거리 끝에서 돌아오며 지나는 적을 꿰뚫는다(실크송의 날 원반)
    };

    /** @brief 부적 둘을 함께 끼면 붙는 조합 효과입니다. */
    REFLECT()
    struct MetroidvaniaSynergyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _first{};
        PROPERTY( Required )
        hashed_string _second{};
        PROPERTY( Min = 0.1 )
        float32 _damageScale{ 1.0f };
    };

    /** @brief 게시판 의뢰 하나입니다. 받은 뒤 @ref _enemy 를 @ref _count 마리 쓰러뜨리고 게시판에 다시 가면 보상을 줍니다. */
    REFLECT()
    struct MetroidvaniaQuestDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _enemy{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY( Min = 0 )
        int32 _reward{ 0 };
        PROPERTY()
        CatalogKey<ItemDef> _charm{}; ///< 보상으로 함께 주는 부적(비어 있으면 없음)
    };

    /** @brief 연속 도전의 한 판입니다(`<Round enemy="warden" heal="true"/>`). */
    REFLECT()
    struct MetroidvaniaRushRound
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _enemy{};
        PROPERTY( Name = "heal" )
        bool _bHeal{ false }; ///< 이 판 앞에서 체력과 도구를 채운다(할로우 나이트 판테온의 벤치 방)
    };

    /**
     * @brief 연속 도전 하나입니다. 도전 지점에서 시작하면 `<Round>` 의 적이 차례로 한 명씩 서고, 모두 죽지 않고 이기면 보상을 줍니다.
     * @details 도전 동안 놓인 적은 빠지고, 도전 상대를 쓰러뜨려도 처치 기록 · 의뢰 · 보스 플래그 · 통화는 생기지 않는다.
     */
    REFLECT()
    struct MetroidvaniaRushDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _reward{ 0 };
        PROPERTY( Units = m )
        float2 _offset{ 1.0f, 0.0f }; ///< 도전 지점에서 상대가 서는 자리까지

        vector<MetroidvaniaRushRound> _listRound{}; ///< 자식 `<Round>`(둘 이상)
    };

    /** @brief 지역 지도 하나입니다(지도 상인에게 삽니다). `_id` 는 `AreaDef::_region` 입니다. */
    REFLECT()
    struct MetroidvaniaRegionMapDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "region", Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _price{ 0 };
    };

    /** @brief 지도에 표시되는 지점입니다(벤치, 기도대, 사슴 정거장). */
    REFLECT()
    struct MetroidvaniaSiteDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _area{};
        PROPERTY()
        bool _bRest{ false }; ///< 쉬는 곳이다. 세이브, 회복, 물약 충전, 적 부활이 일어나고 되살아날 위치가 된다
        PROPERTY()
        bool _bFastTravel{ false }; ///< 빠른 이동 정거장이다(한 번 열어야 쓸 수 있다)
        PROPERTY()
        hashed_string _quest{}; ///< 게시판이면 거는 `<Quest>`
        PROPERTY()
        hashed_string _rush{}; ///< 도전 지점이면 거는 `<Rush>`
    };

    /** @brief 방에 놓인 줍는 것입니다(가면 조각, 능력, 부적). 지도 표시와 수집률이 이것을 셉니다. */
    REFLECT()
    struct MetroidvaniaPickupDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _area{};
        PROPERTY()
        hashed_string _ability{}; ///< 주우면 얻는 능력(비어 있으면 없음, 있으면 앞에 적은 `<Ability>` 여야 한다)
        PROPERTY()
        CatalogKey<ItemDef> _charm{}; ///< 주우면 얻는 부적 아이템(비어 있으면 없음). `MetroidvaniaCharm` 조각이 붙어야 하고, 다른 파일이라 판을 열 때 `MetroidvaniaCharmLoadout::make` 가 본다
        PROPERTY( Min = 0 )
        int32 _notches{ 0 }; ///< 주우면 늘어나는 부적 슬롯 수(슬롯 조각)
        PROPERTY( Min = 0 )
        int32 _flaskChargeUpgrades{ 0 }; ///< 주우면 올라가는 물약 충전 상한 횟수(규칙 `_flaskMaxCharges` 가 상한)
        PROPERTY( Min = 0 )
        int32 _flaskPotencyUpgrades{ 0 }; ///< 주우면 올라가는 물약 회복량 강화 횟수
    };

    /** @brief 적 한 종류입니다. */
    REFLECT()
    struct MetroidvaniaEnemyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "loot" )
        hashed_string _lootTable{}; ///< 기반 `LootCatalog` 의 테이블(비어 있으면 없음)
        PROPERTY()
        FlagName _flag{}; ///< 보스를 쓰러뜨리면 켜는 플래그(보스는 반드시 적는다)
        PROPERTY( Min = 0 )
        int32 _currency{ 0 };
        PROPERTY()
        bool _bBoss{ false }; ///< 보스는 쉬어도 다시 나오지 않는다
        PROPERTY()
        bool _bGuard{ false }; ///< 준비 동작 중이 아니면 서서 막는다(플레이어와 같은 방어 판정)
        PROPERTY( Min = 0.0 )
        float32 _guardCostScale{ 1.0f }; ///< 가드 게이지 비용 배율(`DefenseState::setModifiers`)
        PROPERTY()
        string _thought{}; ///< 곁에서 귀 기울이면 HUD 에 뜨는 속마음(비어 있으면 들리는 것이 없다)
        PROPERTY()
        hashed_string _pattern{}; ///< 움직임과 공격을 정하는 `<Pattern>`(비어 있으면 제자리에서 닿는 거리의 플레이어를 친다)
        PROPERTY( Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 2.0f }; ///< 패턴 상태의 `moveX` 1 에 해당하는 걷는 속도

        StrikeRules _strike{}; ///< 자식 `<Strike>`(방향 · 부위 · 카운터 · 일격 처치). 적지 않으면 아무 효과가 없다
    };

    /** @brief 장르 규칙 수치입니다. 스칼라 칸은 `<Rules>` 의 스키마이고, 통화는 루트, 체력 · 스태미나 · 방어 규칙은 각자의 원소에서 읽습니다. */
    REFLECT()
    struct MetroidvaniaRules
    {
        REFLECT_BODY();

        hashed_string   _currency{ "geo" }; ///< 죽으면 떨어뜨리는 통화의 이름(표시용, 루트 `currency`)
        HealthRules     _health{};          ///< 체력과 강인도(`poise`)
        RegenGaugeRules _stamina{};
        DefenseRules    _defense{}; ///< 방어 규칙(`<Defense>`). 패리 창(`<Parry>`)이 하나 이상 있어야 하고 가드 게이지는 스태미나다
        PROPERTY( Min = 0.0 )
        float32 _flaskHeal{ 40.0f }; ///< 물약 한 번에 차는 체력
        PROPERTY( Min = 0.0 )
        float32 _flaskHealPerUpgrade{ 10.0f }; ///< 물약을 강화할 때마다 더해지는 회복량
        PROPERTY( Name = "attackStamina", Min = 0.0 )
        float32 _attackStaminaCost{ 15.0f }; ///< 공격 한 번의 스태미나 비용
        PROPERTY( Name = "heavyAttackStamina", Min = 0.0 )
        float32 _heavyAttackStaminaCost{ 24.0f }; ///< 강공 한 번의 스태미나 비용
        PROPERTY( Name = "dodgeStamina", Min = 0.0 )
        float32 _dodgeStaminaCost{ 20.0f }; ///< 구르기와 회피의 스태미나 비용
        PROPERTY( Name = "corpseRadius", Min = 0.0 )
        float32 _corpseRecoverRadius{ 1.5f }; ///< 이 거리 안에서 시체를 되찾을 수 있다
        PROPERTY( Name = "overcharmDamageScale", Min = 1.0 )
        float32 _overcharmDamageTakenScale{ 2.0f }; ///< 슬롯을 넘겨 꼈을 때 받는 피해 배율
        PROPERTY( Min = 0 )
        int32 _flaskCharges{ 2 }; ///< 처음 물약 충전 수
        PROPERTY( Min = "_flaskCharges" )
        int32 _flaskMaxCharges{ 5 }; ///< 충전 수 업그레이드의 상한
        PROPERTY( Min = 0 )
        int32 _charmNotches{ 3 }; ///< 처음 부적 슬롯 수
        PROPERTY( Name = "overcharm" )
        bool _bAllowOvercharm{ true }; ///< 빈 슬롯이 하나라도 있으면 넘겨 낄 수 있다(할로우 나이트)
        PROPERTY( Min = 0 )
        int32 _soulMax{ 99 }; ///< 영혼 칸의 상한
        PROPERTY( Min = 0 )
        int32 _soulPerHit{ 11 }; ///< 피해가 들어간 공격 한 번이 모으는 영혼
        PROPERTY( Min = 1 )
        int32 _focusCost{ 33 }; ///< 집중 한 번이 쓰는 영혼
        PROPERTY( Min = 0.0 )
        float32 _focusHeal{ 30.0f }; ///< 집중 한 번이 채우는 체력
        PROPERTY( Min = 0.1, Units = s )
        Duration _focusTime{ Duration::fromMilliseconds( 900 ) }; ///< 누른 채 버텨야 하는 시간
        PROPERTY( Min = 0.0 )
        float32 _pogoSpeed{ 11.0f }; ///< 아래 베기가 닿으면 튀어 오르는 속도(m/s)
        PROPERTY( Min = 0 )
        int32 _deathLimit{ 0 }; ///< 이만큼 죽으면 판을 진다(0 이면 몇 번이든 되살아난다)
        PROPERTY()
        bool _bMapVisitedOnRest{ false }; ///< 켜면 지도를 사도 지역이 드러나지 않고, 쉴 때까지 방문한 방만 지도에 적힌다(할로우 나이트의 깃펜)
    };

    /** @brief 루트 `<Metroidvania>` 의 속성입니다. */
    REFLECT()
    struct MetroidvaniaCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( DefaultName )
        hashed_string _currency{ "geo" };
    };

    /**
     * @class MetroidvaniaCatalog
     * @brief 다음 형식의 XML 을 읽는 카탈로그입니다. `<Metroidvania currency="geo"><Rules flaskCharges="2" .../><Health max="100" poise="30"/><Stamina max="100" regenRate="40"/>
     *        <Defense guardCost="1"><Parry><Window grade="Perfect" early="0.06" late="0.02"/></Parry></Defense><Ability id="dash" name="Dash" flag="ability.dash"><Motor dash="1" airDashCount="1"/></Ability>
     *        <Map region="crossroads" price="30"/><Site id="bench1" area="dirtmouth" rest="true"/>
     *        <Pickup id="mask1" area="hall"/><Pickup id="strength" area="hall" charm="strength"/><Enemy id="husk" currency="5" loot="husk"/><Enemy id="hornet" boss="true" flag="boss.hornet" currency="300" pattern="stalk"/>
     *        <Pattern id="stalk" start="walk"><State id="walk" moveX="1" near="1.5" onNear="slash"/><State id="slash" attack="true" frames="40" next="walk"/></Pattern></Metroidvania>`
     * @details 규칙(루트 · Rules · Health · Stamina · Defense · BaseMotor)에 오류가 있거나 패리 창 · 기본 몸 규칙(`<BaseMotor runSpeed="7" .../>`, 모든 칸 필수)이 없으면 읽기 실패다. 스키마를 어긴 원소는 넣지 않고 오류로 남긴다.
     */
    class SW_KIT_API MetroidvaniaCatalog : public XMLCatalog<MetroidvaniaCatalog>
    {
        friend class XMLCatalog<MetroidvaniaCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.metroidvania.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( metroidvania );

        MetroidvaniaCatalog();

        const MetroidvaniaAbilityDef*   findAbility( const hashed_string& id ) const { return _abilityCatalog.find( id ); }
        const MetroidvaniaRegionMapDef* findRegionMap( const hashed_string& region ) const { return _mapCatalog.find( region ); }
        const MetroidvaniaSiteDef*      findSite( const hashed_string& id ) const { return _siteCatalog.find( id ); }
        const MetroidvaniaPickupDef*    findPickup( const hashed_string& id ) const { return _pickupCatalog.find( id ); }
        const MetroidvaniaEnemyDef*     findEnemy( const hashed_string& id ) const { return _enemyCatalog.find( id ); }

        const MetroidvaniaCrestDef* findCrest( const hashed_string& id ) const { return _crestCatalog.find( id ); }
        const MetroidvaniaToolDef*  findTool( const hashed_string& id ) const { return _toolCatalog.find( id ); }
        const MetroidvaniaQuestDef* findQuest( const hashed_string& id ) const { return _questCatalog.find( id ); }
        const MetroidvaniaRushDef*  findRush( const hashed_string& id ) const { return _rushCatalog.find( id ); }
        const AIPatternDef*         findPattern( const hashed_string& id ) const { return _patternCatalog.find( id ); }
        /** @brief 적 패턴 전부입니다(`AIPatternBrain` 이 빌려 상태를 되살릴 때 id 로 찾는다). */
        const GameCatalog<AIPatternDef>& getPatternCatalog() const { return _patternCatalog; }

        const vector<MetroidvaniaCrestDef>&   getCrests() const { return _crestCatalog.getAll(); }
        const vector<MetroidvaniaSynergyDef>& getSynergies() const { return _synergyCatalog.getAll(); }
        const vector<MetroidvaniaQuestDef>&   getQuests() const { return _questCatalog.getAll(); }
        const vector<MetroidvaniaSiteDef>&    getSites() const { return _siteCatalog.getAll(); }
        const vector<MetroidvaniaEnemyDef>&   getEnemies() const { return _enemyCatalog.getAll(); }
        const vector<MetroidvaniaAbilityDef>& getAbilities() const { return _abilityCatalog.getAll(); }
        const vector<MetroidvaniaPickupDef>&  getPickups() const { return _pickupCatalog.getAll(); }
        const vector<MetroidvaniaRushDef>&    getRushDefs() const { return _rushCatalog.getAll(); }
        const MetroidvaniaRules&              getRules() const { return _rules; }
        MetroidvaniaRules&                    getRules() { return _rules; }
        /** @brief 능력을 얻기 전 몸의 움직임 규칙(`<BaseMotor>`)입니다. 로드에 성공한 카탈로그는 반드시 가진다(감사 K-4 — 기본 생성한 설정으로 몸을 열지 않는다). */
        const PlatformerSettings& getBaseMotor() const { return _baseMotor; }

    private:
        static constexpr const utf8* kXMLRootName = "Metroidvania"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadRules( const XMLNode& root, ValidationContext& context );
        [[nodiscard]] bool           loadAbility( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadEnemy( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRush( const XMLNode& node, ValidationContext& context );
        /** @brief `<Pattern>` 하나를 읽습니다. 이 키트의 적은 쏘지 않으므로 쏘는 상태(`fire`)는 오류다. */
        [[nodiscard]] bool loadPattern( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<MetroidvaniaCatalog> _elementRows{};
        GameCatalog<MetroidvaniaAbilityDef>      _abilityCatalog;
        GameCatalog<MetroidvaniaRegionMapDef>    _mapCatalog{ _elementRows.add<&MetroidvaniaCatalog::_mapCatalog>( "Map" ) };
        GameCatalog<MetroidvaniaSiteDef>         _siteCatalog{ _elementRows.add<&MetroidvaniaCatalog::_siteCatalog>( "Site" ) };
        GameCatalog<MetroidvaniaPickupDef>       _pickupCatalog{ _elementRows.add<&MetroidvaniaCatalog::_pickupCatalog>( "Pickup" ) };
        GameCatalog<MetroidvaniaEnemyDef>        _enemyCatalog;
        GameCatalog<MetroidvaniaCrestDef>        _crestCatalog{ _elementRows.add<&MetroidvaniaCatalog::_crestCatalog>( "Crest" ) };
        GameCatalog<MetroidvaniaToolDef>         _toolCatalog{ _elementRows.add<&MetroidvaniaCatalog::_toolCatalog>( "Tool" ) };
        GameCatalog<MetroidvaniaSynergyDef>      _synergyCatalog{ _elementRows.add<&MetroidvaniaCatalog::_synergyCatalog>( "Synergy" ) };
        GameCatalog<MetroidvaniaQuestDef>        _questCatalog{ _elementRows.add<&MetroidvaniaCatalog::_questCatalog>( "Quest" ) };
        GameCatalog<MetroidvaniaRushDef>         _rushCatalog;
        GameCatalog<AIPatternDef>                _patternCatalog;
        MetroidvaniaRules                        _rules;
        PlatformerSettings                       _baseMotor;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<MetroidvaniaCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, MetroidvaniaCatalog );
} // namespace sw
