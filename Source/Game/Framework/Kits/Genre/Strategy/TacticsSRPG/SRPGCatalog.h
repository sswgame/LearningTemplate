/**
 * @file SRPGCatalog.h
 * @brief 택틱스 SRPG 의 데이터를 담습니다. 지형(이동 타입별 비용, 방어, 회피), 무기(사거리, 위력, 명중, EN, 탄수, MAP 병기, 격투와 사격, 반격),
 *        기체(HP, EN, 이동력, 이동 타입, 지형 적성, 크기, 무기, 개발 트리), 파일럿(능력치, 성장, 경험치 곡선)을 정의합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 유닛 크기입니다. 클수록 맞히기 쉽습니다(값의 차이가 명중 보정이다). */
    ENUM()
    enum class SRPGUnitSize : int32
    {
        S = 0,
        M,
        L,
        LL,
    };

    /** @brief 이동 타입입니다. 지형의 이동 비용과 적성은 이 순서("지상 공중 우주 수중")로 적습니다. */
    ENUM()
    enum class SRPGMoveKind : uint8
    {
        Ground = 0,
        Air,
        Space,
        Water,
    };

    /** @brief 지형 적성입니다. 값이 곧 명중 · 회피에 곱하는 %이고, `None` 은 그 영역에 들어갈 수 없습니다. */
    ENUM()
    enum class SRPGAptitude : uint8
    {
        None = 0,
        D    = 60,
        C    = 80,
        B    = 90,
        A    = 100,
        S    = 120,
    };

    /** @brief 무기가 사용하는 파일럿 능력치입니다. */
    ENUM()
    enum class SRPGWeaponKind : uint8
    {
        Shooting = 0, ///< 사격
        Melee,        ///< 격투
        Awaken,       ///< 각성(뉴타입, 핀 판넬 류)이다. 기력 조건을 함께 둔다
    };

    /** @brief MAP 병기의 범위를 어디에 놓는지 나타냅니다. */
    ENUM()
    enum class SRPGMapAnchor : uint8
    {
        None = 0, ///< MAP 병기가 아니다
        Self,     ///< 쏘는 쪽이 기준이다. 패턴은 동쪽(+x)을 보는 모양으로 적고 겨눈 방향으로 돌린다(빔 일직선, 부채꼴)
        Target,   ///< 겨눈 셀이 기준이다. 사거리 안의 셀을 골라 그 둘레를 친다(폭격, 미사일 일제사)
    };

    /** @brief 파일럿 능력치의 종류입니다. */
    enum class SRPGPilotStat : uint8
    {
        Shooting = 0,
        Melee,
        Reaction, ///< 반응이다. 명중과 회피에 쓴다
        Awaken,   ///< 각성이다. 각성 무기의 위력과 크리티컬에 쓴다
        Defense,  ///< 수비이다. 받는 피해를 줄인다
        Count,
    };

    /** @brief 이동 타입의 개수입니다. */
    static constexpr int32 kSRPGMoveTypeCount = 4;

    static constexpr int32 kSRPGBlockedCost      = -1; ///< 이동 비용이 이 값이면 들어갈 수 없는 셀이다
    static constexpr int32 kSRPGDefaultPilotStat = 10; ///< 파일럿 능력치의 기본값이다(운 칸 제외)
    /** @brief 파일럿 능력치의 개수입니다. */
    static constexpr int32 kSRPGPilotStatCount = static_cast<int32>( SRPGPilotStat::Count );

    /** @brief 파일럿 능력치 다섯 칸입니다. `<Pilot>` 원소의 속성과 그 `<Growth>` 자식이 이 칸으로 읽힌다. 적지 않은 칸은 Def 가 정한 초기값이다. */
    REFLECT()
    struct SW_KIT_API SRPGPilotStats
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _shooting{ 0 };
        PROPERTY()
        int32 _melee{ 0 };
        PROPERTY()
        int32 _reaction{ 0 };
        PROPERTY()
        int32 _awaken{ 0 };
        PROPERTY()
        int32 _defense{ 0 };

        /** @brief @p stat 칸의 값입니다. `Count` 는 0 이다. */
        [[nodiscard]] int32 get( SRPGPilotStat stat ) const;
    };

    /** @brief 지형 하나입니다. */
    REFLECT()
    struct SRPGTerrainDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "cost", Min = -1 )
        int32 _arrMoveCost[kSRPGMoveTypeCount]{ 1, 1, 1, 1 }; ///< 이동 타입별로 들어가는 비용이다. `kSRPGBlockedCost`(-1)이면 들어갈 수 없다
        PROPERTY( Name = "defense" )
        int32 _defenseBonus{ 0 }; ///< 받는 쪽의 방어력 보정(%)
        PROPERTY( Name = "evasion" )
        int32 _evasionBonus{ 0 }; ///< 받는 쪽의 회피 보정(명중률에서 빼는 %p)
        PROPERTY()
        SRPGMoveKind _domain{ SRPGMoveKind::Ground }; ///< 이 셀에 선 유닛이 쓰는 적성이다(공중 유닛은 지상과 수중 위에서 공중 적성을 쓴다)
        PROPERTY( Min = 0 )
        int32 _height{ 0 }; ///< 높이 단이다. 높은 쪽이 명중 이득을 보고, 낮은 칸으로 밀려 떨어지면 낙하 피해를 받는다
        PROPERTY()
        hashed_string _surface{}; ///< 처음 깔린 원소 재질(원소 표의 `<Material id>`)이다. 비면 맨땅
    };

    /** @brief 무기 하나입니다. */
    REFLECT()
    struct SRPGWeaponDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "pattern" )
        vector<int2> _listMapOffset{}; ///< MAP 병기의 범위 패턴이다(기준 셀에서의 상대 위치)
        PROPERTY( Min = 0 )
        int32 _minRange{ 1 };
        PROPERTY( Min = "_minRange" )
        int32 _maxRange{ 1 };
        PROPERTY( Min = 0 )
        int32 _power{ 1000 };
        PROPERTY( Name = "hit" )
        int32 _hitBonus{ 0 }; ///< 명중 보정(%p)
        PROPERTY( Name = "crit" )
        int32 _critBonus{ 0 }; ///< 크리티컬 보정(%p)
        PROPERTY( Name = "en", Min = 0 )
        int32 _enCost{ 0 }; ///< 한 번 쓸 때 드는 EN
        PROPERTY( Min = 0 )
        int32 _ammo{ 0 }; ///< 탄수이다(0 이면 탄 없이 EN 만 쓴다)
        PROPERTY( Name = "morale", Min = 0 )
        int32 _moraleRequired{ 0 }; ///< 이 기력 이상이어야 쓸 수 있다
        PROPERTY()
        SRPGWeaponKind _kind{ SRPGWeaponKind::Shooting };
        PROPERTY( Name = "map" )
        SRPGMapAnchor _mapAnchor{ SRPGMapAnchor::None };
        PROPERTY()
        bool _bCounter{ true }; ///< 반격에 쓸 수 있다
        PROPERTY()
        bool _bPostMove{ true }; ///< 이동한 뒤에도 쓸 수 있다(G 제네레이션의 P 무기)
        PROPERTY()
        hashed_string _element{}; ///< 겨눈 셀의 표면에 가하는 자극(원소 표의 `<Stimulus id>`, 예: Fire)이다. 비면 없다

        bool isMap() const { return _mapAnchor != SRPGMapAnchor::None; }
        bool usesAmmo() const { return _ammo > 0; }
    };

    /** @brief 개발 분기 하나입니다. 기체 레벨이 @p _requiredLevel 이상이면 @p _unitID 로 바꿀 수 있습니다. */
    REFLECT()
    struct SRPGUpgradePath
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _unitID{};
        PROPERTY( Min = 1 )
        int32 _requiredLevel{ 1 };
    };

    /** @brief 기체(유닛) 하나입니다. */
    REFLECT()
    struct SRPGUnitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "weapons" )
        vector<hashed_string> _listWeaponID{};
        PROPERTY( Name = "developsTo" )
        vector<SRPGUpgradePath> _listDevelop{}; ///< `기체:레벨` 목록이다
        PROPERTY( Min = 1 )
        int32 _hp{ 3000 };
        PROPERTY( Min = 0 )
        int32 _en{ 100 };
        PROPERTY( Min = 0 )
        int32 _move{ 5 };
        PROPERTY( Min = 0 )
        int32 _armor{ 500 }; ///< 장갑이다. 받는 피해에서 빠진다
        PROPERTY()
        int32 _mobility{ 0 }; ///< 운동성이다. 회피에 쓴다(명중률에서 빼는 %p)
        PROPERTY( Min = 0 )
        int32 _supportRepair{ 0 }; ///< 지원 유닛: 제 차례가 시작될 때 이웃한 아군의 HP 를 이만큼 고친다(0 이면 고치지 않는다)
        PROPERTY( Min = 0 )
        int32 _supportSupply{ 0 }; ///< 지원 유닛: 제 차례가 시작될 때 이웃한 아군의 EN 을 이만큼 채운다(0 이면 채우지 않는다)
        PROPERTY( Min = 0 )
        int32 _drawWeight{ 0 }; ///< 뽑기에서 이 기체가 나오는 몫의 무게이다(0 이면 뽑기에 나오지 않는다)
        PROPERTY()
        SRPGUnitSize _size{ SRPGUnitSize::M };
        PROPERTY( Name = "aptitude" )
        SRPGAptitude _arrAptitude[kSRPGMoveTypeCount]{ SRPGAptitude::A, SRPGAptitude::A, SRPGAptitude::A, SRPGAptitude::A }; ///< 이동 타입별 지형 적성이다
        PROPERTY()
        SRPGMoveKind _moveType{ SRPGMoveKind::Ground };
    };

    /** @brief 파일럿 하나입니다. 레벨 L 의 능력치는 `기본 + 성장 x (L - 1)` 입니다. */
    REFLECT()
    struct SW_KIT_API SRPGPilotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string         _name{};
        SRPGPilotStats _stats{ kSRPGDefaultPilotStat, kSRPGDefaultPilotStat, kSRPGDefaultPilotStat, 0, kSRPGDefaultPilotStat }; ///< 레벨 1 능력치(원소의 속성)
        SRPGPilotStats _growth{ 1, 1, 1, 0, 1 };                                                                                ///< 레벨당 성장치(`<Growth>` 자식)

        int32 computeStat( SRPGPilotStat stat, int32 level ) const;
    };

    /** @brief 차례 방식입니다. */
    ENUM()
    enum class SRPGTurnMode : uint8
    {
        Phases = 0, ///< 아군, 적, 제3세력 페이즈 순서로 진행하고, 팀의 모든 유닛이 행동하면 다음 페이즈로 넘긴다(G 제네레이션, 파이어 엠블렘)
        Individual, ///< 유닛마다 반응과 운동성 순서로 진행한다(`TurnOrder` 라운드제)
    };

    /** @brief 사기 단계 하나입니다. 기력이 `_morale` 이상인 유닛은 이 단계의 명중 · 크리티컬 보정을 받습니다. `<Rules moraleTiers="130:5:10 150:10:25">` 의 한 낱말(`기력:명중:크리티컬`)이다. */
    REFLECT()
    struct SRPGMoraleTier
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0 )
        int32 _morale{ 0 };
        PROPERTY()
        int32 _hitBonus{ 0 }; ///< 명중 보정(%p)
        PROPERTY()
        int32 _critBonus{ 0 }; ///< 크리티컬 보정(%p)
    };

    /**
     * @brief 규칙의 수치입니다. 확률은 %, 보정은 %p 입니다.
     * @details 규칙 자산이다 — SRPG 카탈로그의 `<Rules …/>` 한 줄이 모든 칸을 적는다(`Required`, 없으면 카탈로그 로드가 실패한다). 전장은 카탈로그에서만 받으므로
     *          게임이 C++ 기본값으로 전장을 열 길이 없다(감사 K-4, Lyra `ULyraExperienceDefinition` · 유니티 `ScriptableObject` 와 같은 자리).
     */
    REFLECT()
    struct SW_KIT_API SRPGRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _baseHit{};
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _baseCrit{};
        PROPERTY( Required, Min = 100 )
        int32 _critPercent{}; ///< 크리티컬 피해 배율(%)
        PROPERTY( Required, Min = 0 )
        int32 _minimumDamage{};
        PROPERTY( Required, Min = 0 )
        int32 _sizeHitStep{}; ///< 크기가 한 단계 차이 날 때마다 주는 명중 보정
        PROPERTY( Required, Min = 0 )
        int32 _moraleStart{};
        PROPERTY( Required, Min = 0 )
        int32 _moraleMin{};
        PROPERTY( Required, Min = 0 )
        int32 _moraleMax{};
        PROPERTY( Required, Min = 0 )
        int32 _moraleOnHit{}; ///< 맞혔을 때
        PROPERTY( Required, Min = 0 )
        int32 _moraleOnKill{}; ///< 격파했을 때(맞혔을 때의 증가에 더해진다)
        PROPERTY( Required, Min = 0 )
        int32 _moraleOnEvade{}; ///< 피했을 때
        PROPERTY( Required, Min = 0 )
        int32 _moraleOnDamaged{}; ///< 맞았을 때
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _supportDefenseReduction{}; ///< 지원 방어로 대신 맞을 때 줄어드는 피해 비율(%)
        PROPERTY( Required, Min = 0 )
        int32 _syncDamagePercent{}; ///< 동기 공격이 주는 피해 비율(%)
        PROPERTY( Required, Min = 0 )
        int32 _dodgePerCell{}; ///< 이동 회피에서 움직인 셀마다 쌓이는 회피(%p)
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _dodgeMax{};
        PROPERTY( Required, Min = 0 )
        int32 _xpHit{}; ///< 맞혔을 때 얻는 경험치
        PROPERTY( Required, Min = 0 )
        int32 _xpKill{}; ///< 격파했을 때 얻는 경험치(맞혔을 때의 경험치에 더해진다)
        PROPERTY( Required, Min = 0 )
        int32 _xpLevelStep{}; ///< 상대와 레벨이 한 단계 차이 날 때마다 더하거나 빼는 경험치
        PROPERTY( Required )
        SRPGTurnMode _turnMode{};
        PROPERTY( Required )
        bool _bZoneOfControl{}; ///< 적과 이웃한 셀에 들어가면 거기서 멈춘다
        PROPERTY( Required )
        bool _bSupportAttack{}; ///< 공격자와 이웃한 아군이 함께 친다
        PROPERTY( Required )
        bool _bSupportDefense{}; ///< 방어자와 이웃한 아군이 대신 맞는다
        PROPERTY( Required )
        bool _bSyncAttack{}; ///< 메탈슬러그 택틱스 방식이다. 같은 적을 사거리에 둔 아군이 함께 쏜다
        PROPERTY( Required )
        bool _bMoveDodge{}; ///< 메탈슬러그 택틱스 방식이다. 움직인 셀 수만큼 회피가 쌓이고, 자기 차례가 오면 0 이 된다
        PROPERTY( Required )
        bool _bMapFriendlyFire{}; ///< MAP 병기가 아군도 친다
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _heightHitBonus{}; ///< 높은 곳에서 치면 더하고 낮은 곳에서 치면 빼는 명중 보정(%p)
        PROPERTY( Required, Min = 0 )
        int32 _climbLimit{}; ///< 한 칸 이동으로 오르내릴 수 있는 높이 단(비행은 무시)
        PROPERTY( Required, Min = 0 )
        int32 _fallDamage{}; ///< 밀려 떨어진 높이 한 단마다 받는 피해
        PROPERTY( Required, Min = 0 )
        int32 _surfaceDamage{}; ///< 불타는 칸에 선 유닛이 턴마다 받는 피해
        PROPERTY( Required, Min = 0 )
        int32 _extraActionLimit{}; ///< 제 차례의 공격으로 격파한 유닛이 한 차례에 다시 행동(이동 · 공격)하는 횟수의 상한이다(G 제네레이션의 찬스 스텝). 0 이면 끈다
        PROPERTY( Required, Min = 0 )
        int32 _drawCost{}; ///< 뽑기 한 번에 드는 자금(게임 안 재화)이다. 0 이면 뽑기가 없다
        PROPERTY( Required, Name = "moraleTiers" )
        vector<SRPGMoraleTier> _listMoraleTier{}; ///< 사기 단계(기력 오름차순). 비면 단계가 없다
        PROPERTY()
        AssetRef<ElementRuleCatalog> _elementTable; ///< 표면 원소 표. 지형 `surface` · 무기 `element` 를 적으면 있어야 한다

        /** @brief 기력 @p morale 이 닿은 사기 단계 수입니다(0 이면 어느 단계도 아니다). n 번째 단계의 보정은 `_listMoraleTier[n - 1]` 이다. */
        int32 countMoraleTier( int32 morale ) const;
    };

    /**
     * @class SRPGCatalog
     * @brief `<SRPGCatalog><Rules baseHit="70" .../><PilotCurve base="100" maxLevel="30"/><UnitCurve .../><Terrain .../><Weapon .../><Unit .../><Pilot .../></SRPGCatalog>` 를 읽습니다.
     * @details 속성 형식은 다음과 같다. 지형은 `cost="1 1 -1 2"`(지상 공중 우주 수중 순서, -1 은 들어갈 수 없음), 기체는 `aptitude="A B None C"`(같은 순서의 `SRPGAptitude`),
     *          `weapons="vulcan,rifle"`, `developsTo="gundam:5 gmcustom:3"`, 무기는 `map="Self" pattern="1,0 2,0 3,0"`, 파일럿은 `shooting="20"` 에 성장치 자식 `<Growth shooting="2"/>` 이다.
     *          경험치 곡선은 기반 클래스 `ExperienceCurve` 의 속성을 그대로 쓴다.
     */
    class SW_KIT_API SRPGCatalog : public XMLCatalog<SRPGCatalog>
    {
        friend class XMLCatalog<SRPGCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.srpg.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        static constexpr const utf8* kDataKind = "srpg";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<SRPGCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".srpg.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `SRPGCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.srpg.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        SRPGCatalog();

        const SRPGTerrainDef* findTerrain( const hashed_string& id ) const { return _terrainCatalog.find( id ); }
        const SRPGWeaponDef*  findWeapon( const hashed_string& id ) const { return _weaponCatalog.find( id ); }
        const SRPGUnitDef*    findUnit( const hashed_string& id ) const { return _unitCatalog.find( id ); }
        const SRPGPilotDef*   findPilot( const hashed_string& id ) const { return _pilotCatalog.find( id ); }
        /** @brief 기체를 적힌 차례로 모두 줍니다(뽑기 묶음 · 계통도가 훑는다). */
        const vector<SRPGUnitDef>& getUnits() const { return _unitCatalog.getAll(); }
        const ExperienceCurve&     getPilotCurve() const { return _pilotCurve; }
        const ExperienceCurve&     getUnitCurve() const { return _unitCurve; }
        /** @brief 규칙(`<Rules>`)입니다. 로드에 성공한 카탈로그는 반드시 한 줄을 가진다. */
        const SRPGRules& getRules() const { return _rules; }
        /** @brief 표면 원소 표입니다. `<Rules elementTable>` 을 적지 않은 카탈로그는 nullptr 입니다(표면 없음). */
        const ElementRuleCatalog* findElementRules() const { return _pElementRules.get(); }

    private:
        static constexpr const utf8* kXMLRootName = "SRPGCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief 지형 · 무기가 적은 표면 이름을 원소 표와 맞춥니다. 표가 없거나 모르는 이름이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool bindElementRules( ValidationContext& context );
        [[nodiscard]] bool loadTerrain( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadWeapon( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadUnit( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadPilot( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<SRPGTerrainDef>        _terrainCatalog;
        GameCatalog<SRPGWeaponDef>         _weaponCatalog;
        GameCatalog<SRPGUnitDef>           _unitCatalog;
        GameCatalog<SRPGPilotDef>          _pilotCatalog;
        ExperienceCurve                    _pilotCurve;
        ExperienceCurve                    _unitCurve;
        SRPGRules                          _rules;
        SharedAssetRef<ElementRuleCatalog> _pElementRules;
        vector<hashed_string>              _listSurfaceName; ///< 읽은 지형이 적은 `surface`
        vector<hashed_string>              _listElementName; ///< 읽은 무기가 적은 `element`
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<SRPGCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, SRPGCatalog );
} // namespace sw
