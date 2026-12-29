/**
 * @file ActionPlatformerCatalog.h
 * @brief 스테이지형 액션 플랫포머의 데이터입니다. 스테이지(체크포인트, 비밀 수집품, 목숨, 기준 시간), 등급 규칙(시간, 피격, 수집), 이동 모드 수치(활공, 갈고리, 드릴),
 *        근접 콤보(기반 `MoveCatalog` 기술 id 의 연결), 패리 반사, 적 패턴(간단한 상태 기계)을 담습니다.
 * @details 검브렐라, 부시덴, 리플레이스드, 페퍼 그라인더 같은 게임이 같은 테이블을 쓴다. 기술의 프레임 데이터는 기반 `MoveCatalog` XML 이 따로 가진다.
 *          정의 구조체는 리플렉션 스키마다 — 기본값은 초기값, 범위는 `PROPERTY( Min · Max )`, 필수는 `Required` 이고 `XMLFields::readProperties` 가 읽는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternDef.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/Match/GradeThreshold.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnRules.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RunUpgradeCatalog;
    class XMLNode;
    struct RunUpgradeDef;

    /** @brief 스테이지 하나입니다. */
    REFLECT()
    struct ActionStageDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "checkpoints" )
        vector<hashed_string> _listCheckpoint{}; ///< 지나가는 순서(앞쪽 체크포인트로 되돌아가지 않는다, 속성 `checkpoints`)
        PROPERTY( Name = "secrets" )
        vector<hashed_string> _listSecret{}; ///< 숨은 수집품(속성 `secrets`)
        PROPERTY( Min = 0.1, Units = s )
        Duration _parTime{ Duration::fromSeconds( 60 ) }; ///< 이 시간 안에 깨면 시간 점수가 만점이다
        PROPERTY( Min = 1 )
        int32 _lives{ 3 }; ///< 처음 목숨(0이 되면 게임 오버이고, 스테이지를 처음부터 다시 시작한다)
        PROPERTY( Min = 1 )
        int32        _hitTolerance{ 5 }; ///< 이만큼 맞으면 피격 점수가 0이다
        RespawnRules _respawn{};         ///< 죽은 뒤 어디서 다시 서는지(자식 `<Respawn>`, 공통 `RespawnFlow` 의 규칙). 적지 않으면 정책이 없고, 부활 흐름을 쓰는 쪽이 시작을 거절한다
    };

    /** @brief 등급 규칙입니다. 점수는 시간, 피격, 수집 점수의 가중 평균에 100을 곱한 값입니다. 등급은 하나 이상, 가중치 합은 0 보다 커야 합니다. */
    REFLECT()
    struct ActionGradingRules
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Grade" )
        vector<GradeThreshold> _listGrade{}; ///< 자식 `<Grade id=".." min=".."/>`, 순서는 상관없다(`GradeThreshold::find`)
        PROPERTY( Name = "time", Min = 0.0 )
        float32 _timeWeight{ 1.0f };
        PROPERTY( Name = "hits", Min = 0.0 )
        float32 _hitWeight{ 1.0f };
        PROPERTY( Name = "collect", Min = 0.0 )
        float32 _collectWeight{ 1.0f };
    };

    /** @brief 이동 모드 수치입니다(기반 몸 위에 얹는 활공, 갈고리, 드릴). 거리는 월드 단위, 시간은 초입니다. */
    REFLECT()
    struct ActionMotorDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1 )
        float32 _glideFallSpeed{ 2.0f }; ///< 우산을 펴면 이 속도보다 빨리 떨어지지 않는다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _glideGravityScale{ 0.35f }; ///< 우산을 펴고 있는 동안 적용하는 중력 배율
        PROPERTY( Min = 0.0 )
        float32 _grappleRange{ 6.0f }; ///< 이 거리 안의 갈고리 지점에 건다
        PROPERTY( Min = 0.1 )
        float32 _grappleMinLength{ 0.75f }; ///< 이보다 가까운 지점에는 걸지 않는다
        PROPERTY( Min = 0.0 )
        float32 _grappleSwingAcceleration{ 14.0f }; ///< 좌우 입력이 진자 접선 방향으로 주는 가속
        PROPERTY( Min = 1.0 )
        float32 _grappleMaxSpeed{ 24.0f };
        PROPERTY()
        bool _bGrappleAnySurface{ false }; ///< 갈고리 지점이 없으면 겨눈 쪽(입력 좌우 + 위)의 벽 타일 겉면에 건다
        PROPERTY( Min = 0.0 )
        float32 _wallRunSpeed{ 0.0f }; ///< 벽을 타고 달려 오르는 속도(0 은 끔)
        PROPERTY( Min = 0.0, Units = s )
        Duration _wallRunTime{ Duration::fromSeconds( 0.6 ) };
        PROPERTY( Min = 0.0 )
        float32 _grappleReelSpeed{ 0.0f }; ///< 걸린 채 점프를 누르고 있으면 이 속도로 줄을 감아 당겨 붙는다(0 은 끔)
        PROPERTY( Min = 0.1 )
        float32 _drillSpeed{ 11.0f }; ///< 흙 속에서 굴착하는 속도
        PROPERTY( Min = 0.0 )
        float32 _drillExitSpeed{ 11.0f }; ///< 흙에서 튀어나올 때의 진행 방향 속도
        PROPERTY( Min = 0.0 )
        float32 _drillJumpSpeed{ 16.0f }; ///< 튀어나올 때 점프를 누르고 있으면 적용하는 위쪽 속도(페퍼 그라인더의 도약)
        PROPERTY( Min = 0.0, Units = s )
        Duration _drillEntryTime{ Duration::fromSeconds( 0.2 ) }; ///< 흙에 닿지 못한 채 이 시간이 지나면 드릴을 그만둔다
    };

    /** @brief 적 · 탄을 거는 사슬(`<Hook>`)입니다. `range` 0 은 끔입니다. */
    REFLECT()
    struct ActionGrapplingHookDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _range{ 0.0f }; ///< 이 거리 안의 적 · 적 탄에 건다(0 은 끔)
        PROPERTY( Min = 0.0 )
        float32 _height{ 1.5f }; ///< 걸 수 있는 높이 차
        PROPERTY( Min = 0.1 )
        float32 _pullSpeed{ 18.0f };
        PROPERTY( Min = 0.0 )
        float32 _holdDistance{ 0.9f }; ///< 끌려온 것이 머무는 눈앞 거리
        PROPERTY( Min = 0.1 )
        float32 _throwSpeed{ 18.0f };
        PROPERTY( Min = 0.1 )
        float32 _throwRange{ 8.0f }; ///< 던진 적이 이만큼 날면 떨어져 다친다
        PROPERTY( Min = 1 )
        int32 _throwDamage{ 1 }; ///< 던진 적과 맞은 적이 받는 피해
        PROPERTY( Min = 1 )
        int32 _dashDamage{ 3 }; ///< 건 채 공격으로 돌진해 베는 피해
        PROPERTY( Min = 0.05, Max = 1.0 )
        float32 _aimScale{ 0.35f }; ///< 조준 중 세상 시간 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _aimTime{ Duration::fromSeconds( 1.5 ) }; ///< 감속을 이어 쓸 수 있는 시간
        PROPERTY( Min = 0.0 )
        float32 _aimRecover{ 0.5f }; ///< 쓰지 않는 1 초에 다시 차는 초
    };

    /** @brief 글자 격자 한 줄(`<Row tiles="##..O.."/>`)입니다. 방에서는 씬의 지형 글자, 컷신에서는 잉크 글자('.' 은 빈 점)입니다. */
    REFLECT()
    struct ActionRoomRowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _tiles{};
    };

    /** @brief 방의 적 하나(`<Enemy pattern="dummy" x="6" y="1.45" health="2"/>`)입니다. */
    REFLECT()
    struct ActionRoomEnemyDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "pattern", Required )
        hashed_string _patternID{};
        PROPERTY( Required )
        float32 _x{ 0.0f };
        PROPERTY( Required )
        float32 _y{ 0.0f };
        PROPERTY( Min = 1 )
        int32 _health{ 2 };
    };

    /**
     * @brief 방에 이어 붙이는 조각 하나(`<RoomPiece id pool>`)입니다. 자식 `<Row>` · `<Enemy>` 의 x 는 조각의 왼쪽 끝이 0 입니다.
     * @details 방(`ActionRoomDef::_piecePool`)이 같은 묶음의 조각을 섞어 붙인다. 이음매가 막히지 않게 줄 수와 양 끝 글자 열이 방의 오른쪽 끝 열과 같아야 한다.
     */
    REFLECT()
    struct ActionRoomPieceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _pool{};
        PROPERTY( XMLForm = Repeated, Name = "Row" )
        vector<ActionRoomRowDef> _listRow{};
        PROPERTY( XMLForm = Repeated, Name = "Enemy" )
        vector<ActionRoomEnemyDef> _listEnemy{};
    };

    /** @brief 갈림길의 방 하나(`<Room id type startX startY>`)입니다. 적을 모두 쓰러뜨리면 지난다. */
    REFLECT()
    struct ActionRoomDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _type{}; ///< 갈림길 노드 종류
        PROPERTY( Required )
        float32 _startX{ 0.0f };
        PROPERTY( Required )
        float32 _startY{ 0.0f };
        PROPERTY()
        hashed_string _cutscene{}; ///< 들어설 때 보이는 `<Cutscene>` id(비면 없음)
        PROPERTY()
        hashed_string _piecePool{}; ///< 오른쪽에 이어 붙이는 `<RoomPiece>` 묶음(비면 적은 그대로의 방)
        PROPERTY( Min = 0 )
        int32 _pieceCount{ 0 }; ///< 이어 붙이는 조각 수
        PROPERTY( Name = "foods" )
        vector<hashed_string> _listFood{}; ///< 지나면 이 가운데 하나를 받는 `<Food>` id
        PROPERTY( XMLForm = Repeated, Name = "Row" )
        vector<ActionRoomRowDef> _listRow{}; ///< 자식 `<Row>`, 위 줄부터
        PROPERTY( XMLForm = Repeated, Name = "Enemy" )
        vector<ActionRoomEnemyDef> _listEnemy{}; ///< 자식 `<Enemy>`
    };

    /** @brief 컷신의 색 하나(`<Ink key="r" color="0.9,0.2,0.2,1"/>`)입니다. */
    REFLECT()
    struct ActionCutscenePaletteColorDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key{}; ///< `<Row>` 에 쓰는 한 글자
        PROPERTY( Required )
        SRGBColor _color{};
    };

    /** @brief 컷신의 그림 한 장(`<Panel text time>` 과 `<Row>`)입니다. */
    REFLECT()
    struct ActionCutscenePanelDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _text{};
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _time{ Duration::fromSeconds( 1 ) };
        PROPERTY( XMLForm = Repeated, Name = "Row" )
        vector<ActionRoomRowDef> _listRow{};
    };

    /** @brief 도트 컷신(`<Cutscene id>`)입니다. 그림은 데이터의 글자 격자라 새 에셋이 없다(상용 엔진의 시퀀서 자리를 이 키트의 상자 그리기에 맞춘 것). */
    REFLECT()
    struct SW_KIT_API ActionCutsceneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( XMLForm = Repeated, Name = "Ink" )
        vector<ActionCutscenePaletteColorDef> _listInk{};
        PROPERTY( XMLForm = Repeated, Name = "Panel" )
        vector<ActionCutscenePanelDef> _listPanel{};

        /** @brief 시작에서 @p elapsed 초 뒤에 보이는 그림 번호입니다. 다 지났으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findPanelIndex( float32 elapsed ) const;
        /** @brief 글자 @p key 의 잉크입니다. 없으면(빈 점) nullptr 입니다. */
        const ActionCutscenePaletteColorDef* findPaletteColor( utf8 key ) const;
    };

    /** @brief 주문의 맞는 범위입니다. */
    ENUM()
    enum class ActionSpellType : uint8
    {
        Bolt = 0, ///< 눈앞의 가장 가까운 적 하나
        Nova,     ///< 범위 안의 적 모두
    };

    /** @brief 주문 하나(`<Spell>`)입니다. 마나를 내고 그 자리에서 맞힙니다. */
    REFLECT()
    struct ActionSpellDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        ActionSpellType _type{ ActionSpellType::Bolt };
        PROPERTY( Required, Min = 1 )
        int32 _damage{ 1 };
        PROPERTY( Required, Min = 0 )
        int32 _mana{ 1 };
        PROPERTY( Required, Min = 0.5 )
        float32 _range{ 6.0f };
    };

    /** @brief 음식 하나(`<Food id name satiety heal upgrade>`)입니다. 먹으면 회복하고 이번 판 동안 강화를 얻으며, 배부름이 한도(`ActionRogueDef::_satietyMax`)를 넘기면 먹지 못합니다. */
    REFLECT()
    struct ActionFoodDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required, Min = 1 )
        int32 _satiety{ 1 };
        PROPERTY( Min = 0 )
        int32 _heal{ 0 };
        PROPERTY()
        CatalogKey<RunUpgradeDef> _upgrade{}; ///< 먹으면 한 랭크 오르는 `Passive` 강화(비면 회복만)
    };

    /** @brief 구출한 NPC 가 준비 단계에 여는 시설(`<Facility npc="smith" room="Battle" upgrades="might"/>`)입니다. 구하기 전에는 그 영구 강화를 팔지 않는다. */
    REFLECT()
    struct ActionRogueFacilityDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "npc", Required )
        hashed_string _npcID{};
        PROPERTY( Name = "room", Required )
        hashed_string _roomType{}; ///< 이 종류의 방을 지나면 구한다
        PROPERTY( Name = "upgrades", Required )
        vector<CatalogKey<RunUpgradeDef>> _listUpgrade{}; ///< 이 시설이 파는 영구 강화. 한 판에서 강화 하나는 한 시설만 판다
    };

    /**
     * @brief 가면 하나(`<Mask id name combo spell swapSpell maxRank="3"><Stats health="2"/><PerRank health="1"/></Mask>`)입니다. 쓴 동안 콤보 · 주문 · 능력치가 이 가면의 것입니다.
     * @details 이 가면으로 바꿔 쓰는 순간 교대 기술(`swapSpell`)이 마나 없이 나간다. 바꿔 쓰기는 콤보 전환이라 재사용 대기 · 기술 중의 캔슬 창은 콤보의 `switchCooldown` · `switchMove` 가 정한다.
     *          자식 `<Stats>` · `<PerRank>`(`RankStatBlock`)는 쓴 동안만 걸리는 능력치다(`ActionRogueStat` 의 이름).
     *          가면을 버리면 남은 든 가면의 랭크가 `maxRank` 까지 하나씩 오른다(Skul 이 버린 머리의 뼛조각으로 든 머리를 올리는 자리).
     */
    REFLECT()
    struct ActionMaskDef : public RankStatBlock
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "combo", Required )
        hashed_string _comboID{}; ///< 기술 카탈로그의 콤보. 한 판의 가면끼리 겹치지 않는다
        PROPERTY( Name = "spell", Required )
        hashed_string _spellID{};
        PROPERTY( Name = "swapSpell", Required )
        hashed_string _swapSpellID{};
        PROPERTY( Name = "maxRank", Min = 1 )
        int32 _maxRank{ 1 };
    };

    /** @brief 판의 챕터 하나(`<Chapter floors="3" columns="3" paths="3">`)입니다. 자식 `<Node>` · `<Floor>` 로 갈림길 지도 하나를 정합니다. 마지막 방을 지나면 다음 챕터의 지도로 이어진다. */
    REFLECT()
    struct SW_KIT_API ActionRogueChapterDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "floors", Min = 2 )
        int32 _floorCount{ 2 };
        PROPERTY( Name = "columns", Min = 1 )
        int32 _columnCount{ 1 };
        PROPERTY( Name = "paths", Min = 1 )
        int32 _pathCount{ 1 };
        PROPERTY( XMLForm = Repeated, Name = "Node" )
        vector<RunNodeRule> _listNodeRule{};
        PROPERTY( XMLForm = Repeated, Name = "Floor" )
        vector<RunForcedFloorDef> _listForcedFloor{};

        /** @brief 이 챕터의 갈림길 설정입니다(음수 층 번호는 끝에서 센다). */
        RunMapRules makeMapRules() const;
    };

    /**
     * @brief 방 갈림길을 도는 판(`<Rogue>`)의 규칙입니다. 자식 `<Chapter>` 를 적은 순서로 돌고 `<Facility>` 는 구출한 NPC 의 시설이다.
     * @details 판마다 `combos` · `spells` 에서 하나씩 뽑는다(Have a Nice Death 의 망토 무기 · 주문 조합).
     *          자식 `<Mask>` 를 적은 판은 가면 둘을 들고 바꿔 쓴다(Skul 의 머리 교대). `startMask` 로 시작하면 콤보 · 주문을 뽑지 않고 쓴 가면의 것을 쓴다.
     */
    REFLECT()
    struct SW_KIT_API ActionRogueDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "combos" )
        vector<hashed_string> _listCombo{};
        PROPERTY( Name = "spells" )
        vector<hashed_string> _listSpell{};
        PROPERTY( Required, Min = 1 )
        int32 _health{ 1 };
        PROPERTY( Required, Min = 0 )
        int32 _mana{ 0 };
        PROPERTY( Name = "manaPerKill", Min = 0 )
        int32 _manaPerKill{ 0 };
        PROPERTY( Min = 0 )
        int32 _gold{ 0 }; ///< 방 하나를 지날 때마다 받는 금화(영구 강화의 값)
        PROPERTY( Name = "returnGoldMax", Min = 0 )
        int32 _returnGoldMax{ 0 }; ///< 판을 마치고(쓰러지거나 이겨) 준비 단계로 들고 돌아가는 금화의 상한. 0 이면 상한이 없다(`capReturnGold`)
        PROPERTY( Min = 0 )
        int32 _satietyMax{ 0 }; ///< 배부름의 한도(0 이면 이 판에서는 음식을 먹지 못한다)
        PROPERTY( Min = 0 )
        int32 _satietyPerRoom{ 0 }; ///< 방 하나를 지날 때마다 꺼지는 배부름
        PROPERTY()
        bool _bEndsOnDeath{ false }; ///< 쓰러지면 준비 단계로 돌아가지 않고 판을 진다(진행은 저장한다)
        PROPERTY()
        hashed_string _startMask{}; ///< 판을 시작하며 쓰는 `<Mask>`(비면 가면 없이 시작해 `combos` · `spells` 에서 뽑는다)
        PROPERTY( Name = "maskRooms" )
        vector<hashed_string>          _listMaskRoom{}; ///< 이 종류의 방을 지나면 들지 않은 가면 가운데 하나를 고른다
        vector<ActionRogueChapterDef>  _listChapter{};  ///< 하나 이상. 마지막 챕터의 마지막 방을 지나면 이긴다
        vector<ActionRogueFacilityDef> _listFacility{};
        vector<ActionMaskDef>          _listMask{}; ///< 자식 `<Mask>`

        /** @brief 이 판의 가면 @p id 입니다. 없으면 nullptr 입니다. */
        const ActionMaskDef* findMask( const hashed_string& id ) const;
        /** @brief 들고 돌아가는 금화 @p gold 를 귀환 상한(`returnGoldMax`)으로 자른 값입니다. 상한이 없으면 그대로입니다. */
        int32 capReturnGold( int32 gold ) const;
        /** @brief 시설이 적은 강화가 모두 @p upgrades 의 영구 강화인지 봅니다. 아니면 오류를 남기고 false 입니다. 강화는 다른 파일이라 판을 여는 쪽이 부른다. */
        [[nodiscard]] bool validateFacilityUpgrades( const RunUpgradeCatalog& upgrades ) const;
    };

    /**
     * @class ActionPlatformerCatalog
     * @brief 다음 형식의 XML 을 읽는 카탈로그입니다. `<ActionPlatformer><Grading time="1" hits="1" collect="1"><Grade id="S" min="90"/></Grading><Body glideFallSpeed="2" .../>
     *        <Defense reflectRadius="1.5" reflectSpeed="1.5" reflectDamage="2" reflectTime="0.133"><Cue type="Parried" hitstop="0.1"/></Defense>
     *        <Stage id="1-1" name="Rooftops" parTime="90" lives="3" hitTolerance="5" checkpoints="cp1,cp2" secrets="gem1,gem2"><Respawn><Policy type="LastCheckpoint"/></Respawn></Stage>
     *        <Pattern id="gunner" start="patrol"><State id="patrol" frames="90" next="aim" onNear="aim" near="5" moveX="1"/>
     *        <State id="aim" frames="20" next="shoot"/><State id="shoot" frames="1" next="patrol" fire="true" fireSpeed="9"/></Pattern></ActionPlatformer>`
     * @details `<Grading>` 과 등급 하나 이상, 몸의 움직임 규칙 `<Motor runSpeed="7" .../>`(모든 칸 필수, 감사 K-4)는 반드시 적는다(없으면 읽기 실패다). 스키마를 어긴 원소는 넣지 않고 오류로 남긴다.
     *          `<RoomPiece>` 는 방에 이어 붙이는 조각, `<Food>` 는 방을 지나면 받는 음식이다.
     *          패턴의 시작 · 이어지는 상태 이름과 조각의 적 패턴 · 방의 음식 · 판의 `startMask` · 가면의 주문은 참조 표(`data_catalog_references.xml` 의 `ActionPlatformer` 줄)가 보고, 틀리면 읽기와 쿠킹이 실패한다.
     */
    class SW_KIT_API ActionPlatformerCatalog : public XMLCatalog<ActionPlatformerCatalog>
    {
        friend class XMLCatalog<ActionPlatformerCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.actionplatformer.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( actionplatformer );

        ActionPlatformerCatalog();

        const ActionStageDef* findStage( const hashed_string& id ) const { return _stageCatalog.find( id ); }
        const AIPatternDef*   findPattern( const hashed_string& id ) const { return _patternCatalog.find( id ); }
        /** @brief 적 패턴 전부입니다(`AIPatternBrain` 이 빌려 상태를 되살릴 때 id 로 찾는다). */
        const GameCatalog<AIPatternDef>& getPatternCatalog() const { return _patternCatalog; }
        const ActionCutsceneDef*         findCutscene( const hashed_string& id ) const { return _cutsceneCatalog.find( id ); }
        const ActionSpellDef*            findSpell( const hashed_string& id ) const { return _spellCatalog.find( id ); }
        const ActionRogueDef*            findRogue( const hashed_string& id ) const { return _rogueCatalog.find( id ); }
        /** @brief 종류 @p type 의 방 중 @p variant 번째(방 수로 돌린다)입니다. 그 종류의 방이 없으면 nullptr 입니다. */
        const ActionRoomDef* findRoom( const hashed_string& type, int32 variant ) const;
        /**
         * @brief 실제로 여는 방을 만듭니다. `findRoom` 이 고른 방에 @p seed 로 섞은 조각과 오른쪽 벽을 붙이고, 음식은 하나만 남깁니다. 그 종류의 방이 없으면 값이 없습니다.
         * @details 같은 @p seed 는 같은 방이라 저장한 판을 읽을 때 지형을 싣지 않고 다시 만든다. 조각은 한 바퀴 다 쓰기 전에는 겹치지 않는다.
         */
        [[nodiscard]] optional<ActionRoomDef> makeRoom( const hashed_string& type, int32 variant, uint32 seed ) const;
        const ActionFoodDef*                  findFood( const hashed_string& id ) const { return _foodCatalog.find( id ); }
        /** @brief 음식이 적은 강화가 모두 @p upgrades 의 `Passive` 인지 봅니다. 아니면 오류를 남기고 false 입니다. 강화는 다른 파일이라 판을 여는 쪽이 부른다. */
        [[nodiscard]] bool            validateFoodUpgrades( const RunUpgradeCatalog& upgrades ) const;
        const ActionGradingRules&     getGrading() const { return _grading; }
        const ActionMotorDef&         getActionMotorSettings() const { return _actionMotorSettings; }
        const ActionGrapplingHookDef& getHookSettings() const { return _hook; }
        /** @brief 몸의 움직임 규칙(`<Motor>`)입니다. 로드에 성공한 카탈로그는 반드시 한 줄을 가진다. */
        const PlatformerSettings& getMotorSettings() const { return _motorSettings; }
        const DefenseRules&       getDefenseRules() const { return _defense; }
        DefenseRules&             getDefenseRules() { return _defense; }

    private:
        static constexpr const utf8* kXMLRootName = "ActionPlatformer"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadGrading( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStage( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPattern( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadDefense( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadHook( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRoom( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRoomPiece( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadFood( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSpell( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCutscene( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRogue( const XMLNode& node, ValidationContext& context );
        /** @brief `<Rogue>` 의 `<Chapter>` 를 모두 읽고, 챕터마다 지도가 그어지는지 봅니다(둘째 챕터의 결함을 판 도중에 알지 않게). */
        [[nodiscard]] static bool loadChapters( const XMLNode& node, ValidationContext& context, ActionRogueDef& inoutRogue );
        /** @brief `<Rogue>` 의 `<Mask>` 를 모두 읽고, 겹친 id · 겹친 콤보 · 판이 읽지 않는 능력치 이름 · 갈림길에 없는 `maskRooms` 를 봅니다. 챕터를 읽은 뒤에 부릅니다. */
        [[nodiscard]] static bool loadMasks( const XMLNode& node, ValidationContext& context, ActionRogueDef& inoutRogue );
        /** @brief `<Rogue>` 가 적은 주문 · 방 종류가 모두 있는지 봅니다(파일 순서와 상관없이 다 읽은 뒤에). 콤보는 기술 카탈로그의 것이라 판을 여는 컴포넌트가 봅니다. */
        [[nodiscard]] bool validateRogues( ValidationContext& context ) const;
        /** @brief 조각을 붙이는 방마다 묶음에 조각이 있고 줄 수와 이음 열이 맞는지 봅니다(어느 씨앗에서도 막힌 방이 나오지 않게). */
        [[nodiscard]] bool validateRoomPieces( ValidationContext& context ) const;
        /** @brief `<Motor>` 한 줄을 읽습니다. 칸이 빠졌거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool loadMotor( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<ActionPlatformerCatalog> _elementRows{};
        GameCatalog<ActionStageDef>                  _stageCatalog;
        GameCatalog<AIPatternDef>                    _patternCatalog;
        GameCatalog<ActionRoomDef>                   _roomCatalog;
        GameCatalog<ActionRoomPieceDef>              _roomPieceCatalog;
        GameCatalog<ActionFoodDef>                   _foodCatalog;
        GameCatalog<ActionSpellDef>                  _spellCatalog;
        GameCatalog<ActionCutsceneDef>               _cutsceneCatalog;
        GameCatalog<ActionRogueDef>                  _rogueCatalog;
        ActionGradingRules                           _grading;
        ActionMotorDef                               _actionMotorSettings{ _elementRows.add<&ActionPlatformerCatalog::_actionMotorSettings>( "Body" ) };
        ActionGrapplingHookDef                       _hook;
        DefenseRules                                 _defense;
        PlatformerSettings                           _motorSettings;
        int32                                        _motorCount; ///< 읽은 `<Motor>` 줄 수(1 이상이어야 로드가 성공한다)
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ActionPlatformerCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, ActionPlatformerCatalog );
} // namespace sw
