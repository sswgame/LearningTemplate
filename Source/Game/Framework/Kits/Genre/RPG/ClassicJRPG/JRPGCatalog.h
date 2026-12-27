/**
 * @file JRPGCatalog.h
 * @brief 클래식 JRPG 의 데이터입니다. 직업(레벨 1 능력치, 레벨당 성장, 배울 주문, 전직 조건 아이템, 기본 공격 피해 유형), 주문과 특기(MP, 내공, 위력, 피해 유형),
 *        합동기(참여 멤버, 콤보 포인트), 무공 비급(숙련 단계별 초식), 적(능력치, 약점, 시전, 잠금), 인카운터 지역(걸음당 확률, 유예 걸음, 무리 가중치)을 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/PassiveLoadout.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct ItemDef;

    /** @brief 능력치입니다. XML 속성 이름은 `JRPGStats` 의 칸 이름(`hp mp str agi vit intellect luck`)입니다. */
    enum class JRPGStat : uint8
    {
        MaxHP = 0,
        MaxMP,
        Strength,
        Agility,
        Vitality,
        Intellect,
        Luck,
        Count,
    };

    /** @brief 능력치 수입니다. */
    static constexpr int32 kJRPGStatCount = static_cast<int32>( JRPGStat::Count );

    /** @brief 능력치 일곱 칸입니다. 직업 · 적 원소의 속성과 직업의 `<Growth>` 자식이 이 칸으로 읽힌다. 적지 않은 칸은 Def 가 정한 초기값이다. */
    REFLECT()
    struct SW_KIT_API JRPGStats
    {
        REFLECT_BODY();

        PROPERTY( Name = "hp", Min = 0 )
        int32 _maxHP{ 0 };
        PROPERTY( Name = "mp", Min = 0 )
        int32 _maxMP{ 0 };
        PROPERTY( Name = "str", Min = 0 )
        int32 _strength{ 0 };
        PROPERTY( Name = "agi", Min = 0 )
        int32 _agility{ 0 };
        PROPERTY( Name = "vit", Min = 0 )
        int32 _vitality{ 0 };
        PROPERTY( Min = 0 )
        int32 _intellect{ 0 };
        PROPERTY( Min = 0 )
        int32 _luck{ 0 };

        /** @brief @p stat 칸의 값입니다. 능력치를 차례로 훑는 쪽(파티의 레벨 계산)이 쓴다. */
        [[nodiscard]] int32 get( JRPGStat stat ) const;
    };

    /** @brief 주문과 특기가 하는 일입니다. */
    ENUM()
    enum class JRPGSpellType : uint8
    {
        Damage = 0,
        Heal,
        Revive,
    };

    /** @brief 대상 범위입니다. */
    ENUM()
    enum class JRPGTargetType : uint8
    {
        One = 0,
        All,
    };

    /** @brief 주인공이 NPC 에게 쓰는 필드 커맨드입니다(옥토패스의 패스 액션). */
    ENUM()
    enum class JRPGFieldCommand : uint8
    {
        None = 0,
        Challenge, ///< 겨루기: NPC 의 상대와 전투
        Ask,       ///< 캐묻기: NPC 가 돈 · 물건을 내준다
    };

    /** @brief 직업 레벨에 배우는 주문 하나입니다. */
    REFLECT()
    struct JRPGLearnEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "spell", Required )
        hashed_string _spellID{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
    };

    /** @brief 직업 하나입니다. 레벨 L 의 능력치는 레벨이 오를 때마다 성장치를 더해서 계산합니다(전직하면 절반에서 다시 시작합니다). */
    REFLECT()
    struct JRPGClassDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        hashed_string _attackType{}; ///< 기본 공격의 피해 유형(잠금 깨기와 약점에 쓰며 "Sword", "Blunt" 같은 값이다)
        PROPERTY()
        hashed_string _attackSound{}; ///< 기본 공격의 사운드 이벤트(`*.audioevents.xml`). 비면 소리가 없다
        PROPERTY( Name = "requires" )
        CatalogKey<ItemDef> _requiredItem{}; ///< 이 직업으로 바꾸려면 가지고 있어야 하는 아이템(DQ3 현자의 깨달음의 책)
        PROPERTY( Name = "manual" )
        hashed_string _manualID{}; ///< 비어 있지 않으면 이 직업이 되는 멤버(처음 만들 때와 전직할 때)가 이 비급을 익힌다(`JRPGParty::learnSkillBook`)
        PROPERTY( Name = "resourceMax", Min = 0 )
        int32 _resourceMax{ 0 }; ///< 직업 고유 전투 자원의 최대치(33 원정대의 캐릭터별 기믹). 0 은 자원 없음
        PROPERTY( Name = "resourceOnAttack", Min = 0 )
        int32 _resourceOnAttack{ 0 }; ///< 기본 공격 한 번에 얻는 자원
        PROPERTY( Name = "resourceOnSpell", Min = 0 )
        int32 _resourceOnSpell{ 0 }; ///< 자원을 쓰지 않는 주문 한 번에 얻는 자원
        PROPERTY( Name = "fieldCommand" )
        JRPGFieldCommand       _fieldCommand{ JRPGFieldCommand::None }; ///< 이 직업의 주인공이 NPC 에게 쓰는 커맨드
        vector<JRPGLearnEntry> _listLearn{};
        vector<JobRequirement> _listRequire{};                 ///< `<Require job="..." level="..."/>` 선행 직업 조건(`JobTree::isMet`)
        JRPGStats              _base{ 20, 0, 5, 5, 5, 5, 5 };  ///< 레벨 1 능력치(원소의 속성)
        JRPGStats              _growth{ 5, 0, 2, 2, 2, 1, 1 }; ///< 레벨당 성장치(`<Growth>` 자식)
    };

    /** @brief 주문, 특기, 무공 초식 하나입니다. */
    REFLECT()
    struct JRPGSpellDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "type" )
        hashed_string _damageType{}; ///< 잠금 깨기와 약점에 쓰는 피해 유형
        PROPERTY()
        hashed_string _castSound{}; ///< 쓸 때의 사운드 이벤트. 비면 소리가 없다
        PROPERTY( Name = "manual" )
        hashed_string _manualID{}; ///< 비어 있지 않으면 그 비급의 초식이다(숙련 단계로 해금되고, 쓸 때마다 숙련이 오른다)
        PROPERTY( Min = 0 )
        int32 _power{ 0 };
        PROPERTY( Name = "mp", Min = 0 )
        int32 _mpCost{ 0 };
        PROPERTY( Name = "inner", Min = 0 )
        int32 _innerCost{ 0 }; ///< 내공(무협 옵션일 때만 본다)
        PROPERTY( Name = "proficiency", Min = 0 )
        int32 _proficiencyGain{ 0 }; ///< 초식을 쓸 때 오르는 비급 숙련
        PROPERTY( Name = "resource", Min = 0 )
        int32 _resourceCost{ 0 }; ///< 쓰는 데 필요한 직업 자원. 0 보다 크면 모은 자원을 모두 쓰는 기술이다
        PROPERTY( Name = "resourceBonus", Min = 0.0 )
        float32 _resourceBonus{ 0.0f }; ///< 쓴 자원 하나마다 위력이 느는 비율
        PROPERTY()
        JRPGSpellType _type{ JRPGSpellType::Damage };
        PROPERTY()
        JRPGTargetType _target{ JRPGTargetType::One };
    };

    /** @brief 합동기 하나(씨 오브 스타즈)입니다. 적힌 멤버가 모두 살아 있고 콤보 포인트가 있으면 쓸 수 있습니다. */
    REFLECT()
    struct JRPGComboDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "members" )
        vector<hashed_string> _listMemberID{}; ///< 참여 멤버의 id(직업이 아니라 캐릭터)
        PROPERTY( Name = "types" )
        vector<hashed_string> _listDamageType{}; ///< 한 번에 여러 잠금을 깰 수 있다
        PROPERTY( Min = 0 )
        int32 _points{ 1 };
        PROPERTY( Min = 0 )
        int32 _power{ 0 };
        PROPERTY()
        JRPGTargetType _target{ JRPGTargetType::One };
    };

    /** @brief 패시브가 전투에서 하는 일입니다. */
    ENUM()
    enum class JRPGPassiveEffect : uint8
    {
        FollowUp = 0, ///< 제 차례에 적의 실드를 깨면 `_value` 비율의 추가 공격을 한 번 더 한다(붕괴 스타레일의 추가 공격)
        BoostStart,   ///< 전투를 부스트 점수 `_value` 만큼 더 가지고 시작한다(옥토패스 서포트 어빌리티)
    };

    /**
     * @brief 패시브 하나입니다. 장비(`item`)가 주는 것은 끼고 있으면 효과가 나고, 직업(`class`)이 주는 것은 배워서 끼워야 효과가 납니다.
     *        둘 다 `battles` 번 이기면 영구히 배운다(`PassiveLoadout`).
     */
    REFLECT()
    struct JRPGPassiveDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        JRPGPassiveEffect _effect{ JRPGPassiveEffect::FollowUp };
        PROPERTY( Min = 0.0 )
        float32 _value{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _cost{ 1 };
        PROPERTY( Name = "battles", Min = 1 )
        int32 _battlesToLearn{ 4 };
        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Name = "class" )
        hashed_string _classID{};
    };

    /** @brief 비급 숙련 단계 하나입니다. 숙련이 이 값 이상이면 이 초식이 열립니다. */
    REFLECT()
    struct JRPGSkillBookLevel
    {
        REFLECT_BODY();

        PROPERTY( Name = "technique", Required )
        hashed_string _techniqueID{};
        PROPERTY( Min = 0 )
        int32 _proficiency{ 0 };
    };

    /** @brief 무공 비급 하나(완다링 소드)입니다. 단계는 숙련 오름차순입니다. */
    REFLECT()
    struct JRPGSkillBookDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string                     _name{};
        vector<JRPGSkillBookLevel> _listStage{};
    };

    /** @brief 적 연속 공격의 한 타가 어떤 공격인지입니다. 받는 방법이 다르다(33 원정대). */
    ENUM()
    enum class JRPGHitType : uint8
    {
        Strike = 0, ///< 패리(피해 없음 · 반격 조건)나 회피(넉넉한 창)로 받는다
        Sweep,      ///< 바닥을 쓰는 공격이라 점프로만 받는다
    };

    /** @brief 적 연속 공격의 한 타입니다. 피해는 같은 적의 보통 공격 × `_scale` 입니다. */
    REFLECT()
    struct JRPGEnemyHit
    {
        REFLECT_BODY();

        PROPERTY()
        JRPGHitType _type{ JRPGHitType::Strike };
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _scale{ 1.0f };
    };

    /** @brief 적 하나입니다. */
    REFLECT()
    struct JRPGEnemyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        hashed_string _attackType{};
        PROPERTY( Name = "cast" )
        hashed_string _castSpellID{}; ///< 비어 있지 않으면 시전하는 적이다
        PROPERTY( Name = "element" )
        vector<hashed_string> _listElement{}; ///< 방어 속성. 약점 · 저항은 상성표(`ElementChart`)가 정한다
        PROPERTY( Name = "locks" )
        vector<hashed_string> _listLock{};                    ///< 시전 중에 적용되는 잠금(피해 유형 하나씩이며, 같은 유형이 여럿일 수 있다)
        vector<JRPGEnemyHit>  _listHit{};                     ///< `<Hit>` 자식들. 있으면 보통 공격이 이 연속 공격이다
        JRPGStats             _stats{ 10, 0, 5, 5, 5, 5, 5 }; ///< 원소의 속성
        PROPERTY( Min = 0 )
        int32 _exp{ 1 };
        PROPERTY( Min = 0 )
        int32 _gold{ 1 };
        PROPERTY( Min = 1 )
        int32 _castTurns{ 2 }; ///< 시전을 시작하고 제 차례가 이만큼 지나면 터진다
        PROPERTY( Min = 1 )
        int32 _castEvery{ 3 }; ///< 제 차례 몇 번에 한 번 시전을 시작하는지
        PROPERTY()
        bool _bBoss{ false }; ///< 도망칠 수 없다
        PROPERTY( Min = 0 )
        int32 _shield{ 0 }; ///< 약점 타격으로 깎는 실드 수(0 은 브레이크 없음)
        PROPERTY( Min = 1.0 )
        float32 _weakSpotMultiplier{ 2.0f }; ///< 조준 사격이 급소에 맞았을 때의 배율
    };

    /** @brief 인카운터 무리 하나입니다. */
    REFLECT()
    struct JRPGEncounterGroup
    {
        REFLECT_BODY();

        PROPERTY( Name = "enemies" )
        vector<hashed_string> _listEnemyID{};
        PROPERTY( Min = 0 )
        int32 _weight{ 1 };
    };

    /** @brief 인카운터 지역 하나입니다. */
    REFLECT()
    struct JRPGAreaDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string              _id{};
        vector<JRPGEncounterGroup> _listGroup{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _rate{ 0.0625f }; ///< 걸음 하나당 조우 확률
        PROPERTY( Name = "grace", Min = 0 )
        int32 _graceSteps{ 0 }; ///< 조우한 뒤 이 걸음 수 동안은 조우하지 않는다
        PROPERTY( Name = "stepsMin", Min = 0 )
        int32 _minSteps{ 0 }; ///< 걸은 거리로 정하는 조우의 하한 걸음 수(`stepsMax` 가 0 이면 보지 않는다)
        PROPERTY( Name = "stepsMax", Min = 0 )
        int32 _maxSteps{ 0 }; ///< 0 보다 크면 조우 사이 걸음 수를 [`stepsMin`, `stepsMax`] 에서 뽑고 `rate` 는 보지 않는다(`StepEncounterMode::Range`). 거리는 걸음 × 판의 걸음 길이다
    };

    /** @brief `<JRPGCatalog>` 루트의 속성입니다. */
    REFLECT()
    struct JRPGCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 전투 보상 · 여관 · 교회 · 필드 금화의 통화
    };

    /**
     * @class JRPGCatalog
     * @brief 다음 구조의 XML 을 읽는 카탈로그입니다. `<JRPGCatalog currency="Gold"><ExperienceCurve .../><Class/><Spell/><Combo/><Manual><Stage/></Manual><Enemy/><Area><Group/></Area></JRPGCatalog>`
     * @details 칸은 각 Def 의 `PROPERTY` 가 스키마다(기본값 = 초기값, 범위 = Min · Max, 이름 `name` 은 필수). 능력치(`JRPGStats`, `hp` ~ `luck`)는
     *          0 이상의 정수이고 적지 않으면 Def 의 초기값이다. 직업의 성장치는 같은 이름으로 `<Growth>` 자식에 적는다. 예시는 다음과 같다.
     *          `<Class id="mage" name="Mage" hp="18" mp="12" str="4" intellect="14" attackType="Blunt" requires=""><Growth mp="4"/><Learn level="1" spell="frizz"/></Class>`
     *          `<Spell id="frizz" type="Damage" mp="2" power="12" type="Fire" target="One"/>`, `<Spell id="pine_cut" manual="pine_sword" inner="20" power="20" type="Sword" proficiency="10"/>`
     *          `<Combo id="eclipse" members="zale,valere" points="3" power="40" types="Sun,Moon" target="All"/>`
     *          `<Manual id="pine_sword"><Stage proficiency="0" technique="pine_cut"/><Stage proficiency="30" technique="pine_storm"/></Manual>`
     *          `<Enemy id="wyrd" hp="120" str="14" agi="6" vit="8" exp="30" gold="20" attackType="Blunt" element="Moon" cast="flame" castTurns="2" castEvery="2" locks="Sword,Moon" boss="false"/>`
     *          `<Area id="field" rate="0.0625" grace="4"><Group enemies="slime,slime" weight="3"/></Area>`
     *          `<Area id="cave" stepsMin="5" stepsMax="8"><Group enemies="bat" weight="1"/></Area>`(걸은 거리로 정하는 조우)
     */
    class SW_KIT_API JRPGCatalog : public XMLCatalog<JRPGCatalog>
    {
        friend class XMLCatalog<JRPGCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.jrpg.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        static constexpr const utf8* kDataType = "jrpg";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<JRPGCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".jrpg.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `JRPGCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.jrpg.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataType, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        JRPGCatalog();

        void clear();

        const JRPGClassDef*         findClass( const hashed_string& id ) const { return _classCatalog.find( id ); }
        const JRPGSpellDef*         findSpell( const hashed_string& id ) const { return _spellCatalog.find( id ); }
        const JRPGComboDef*         findCombo( const hashed_string& id ) const { return _comboCatalog.find( id ); }
        const JRPGSkillBookDef*     findSkillBook( const hashed_string& id ) const { return _manualCatalog.find( id ); }
        const JRPGEnemyDef*         findEnemy( const hashed_string& id ) const { return _enemyCatalog.find( id ); }
        const vector<JRPGEnemyDef>& getEnemies() const { return _enemyCatalog.getAll(); }
        const JRPGAreaDef*          findArea( const hashed_string& id ) const { return _areaCatalog.find( id ); }
        const ExperienceCurve&      getCurve() const { return _curve; }
        const JRPGPassiveDef*       findPassive( const hashed_string& id ) const { return _passiveCatalog.find( id ); }
        /** @brief 패시브의 비용 · 숙련 표입니다(적힌 차례). 비용 상한 `_budget` 은 판이 정한다. */
        const PassiveRules& getPassiveRules() const { return _passiveRules; }
        /** @brief 이 판의 돈이 쓰는 통화입니다(루트 `currency`). */
        const hashed_string& getCurrency() const { return _currency; }

    private:
        static constexpr const utf8* kXMLRootName = "JRPGCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadClass( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCombo( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSkillBook( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadEnemy( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadArea( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPassive( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<JRPGClassDef>     _classCatalog;
        GameCatalog<JRPGSpellDef>     _spellCatalog;
        GameCatalog<JRPGComboDef>     _comboCatalog;
        GameCatalog<JRPGSkillBookDef> _manualCatalog;
        GameCatalog<JRPGEnemyDef>     _enemyCatalog;
        GameCatalog<JRPGAreaDef>      _areaCatalog;
        ExperienceCurve               _curve;
        GameCatalog<JRPGPassiveDef>   _passiveCatalog;
        PassiveRules                  _passiveRules;
        hashed_string                 _currency;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<JRPGCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, JRPGCatalog );
} // namespace sw
