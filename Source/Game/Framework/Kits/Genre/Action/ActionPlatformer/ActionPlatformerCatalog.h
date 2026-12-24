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
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Movement/PlatformerMotor2D.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/Match/GradeThreshold.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnRules.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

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
} // namespace sw

namespace sw
{
    /** @brief 등급 규칙입니다. 점수는 시간, 피격, 수집 점수의 가중 평균에 100을 곱한 값입니다. 등급은 하나 이상, 가중치 합은 0 보다 커야 합니다. */
    REFLECT()
    struct ActionGradingRules
    {
        REFLECT_BODY();

        vector<GradeThreshold> _listGrade{}; ///< 자식 `<Grade id=".." min=".."/>`, 순서는 상관없다(`GradeThreshold::find`)
        PROPERTY( Name = "time", Min = 0.0 )
        float32 _timeWeight{ 1.0f };
        PROPERTY( Name = "hits", Min = 0.0 )
        float32 _hitWeight{ 1.0f };
        PROPERTY( Name = "collect", Min = 0.0 )
        float32 _collectWeight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 이동 모드 수치입니다(기반 몸 위에 얹는 활공, 갈고리, 드릴). 거리는 월드 단위, 시간은 초입니다. */
    REFLECT()
    struct ActionBodyDef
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
} // namespace sw

namespace sw
{
    /** @brief 적 · 탄을 거는 사슬(`<Hook>`)입니다. `range` 0 은 끔입니다. */
    REFLECT()
    struct ActionHookDef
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
} // namespace sw

namespace sw
{
    /** @brief 근접 콤보 하나입니다. 기반 `MoveCatalog` 기술 id 를 순서대로 연결한 것이며, 다음 기술로 가려면 그 기술의 캔슬 창이 열려 있어야 합니다. */
    REFLECT()
    struct ActionComboDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "moves" )
        vector<hashed_string> _listMove{}; ///< 속성 `moves`(하나 이상)
        PROPERTY( Name = "buffer", Min = 0 )
        int32 _attackBufferFrames{ 8 }; ///< 공격 버튼을 이 프레임 수만큼 기억한다(콤보를 미리 누를 수 있다)
        PROPERTY( Name = "switchMove" )
        hashed_string _switchMove{}; ///< 기술 중 이 콤보로 전환할 때 내는 진입 공격. 비면 쉬는 중에만 전환한다
        PROPERTY( Name = "switchCooldown", Min = 0 )
        int32 _switchCooldownFrames{ 0 }; ///< 이 콤보로 전환한 뒤 다시 전환하지 못하는 프레임 수
    };
} // namespace sw

namespace sw
{
    /** @brief 적 패턴의 상태 하나입니다. 이어지는 상태 이름은 같은 패턴 안에 있어야 합니다. */
    REFLECT()
    struct ActionPatternStateDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _next{}; ///< `_frames` 가 지나면 갈 상태(비어 있으면 이 상태에 머문다)
        PROPERTY()
        hashed_string _onNear{}; ///< 플레이어가 `_nearRange` 안에 있으면 바로 갈 상태
        PROPERTY()
        hashed_string _onHit{}; ///< 맞으면 갈 상태(경직)
        PROPERTY( Name = "near", Min = 0.0 )
        float32 _nearRange{ 0.0f };
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _moveX{ 0.0f }; ///< 이 상태의 좌우 이동(−1..1, 바라보는 쪽 기준)
        PROPERTY( Min = 0.0 )
        float32 _fireSpeed{ 10.0f }; ///< 쏘는 탄의 속도
        PROPERTY( Min = 1 )
        int32 _frames{ 60 };
        PROPERTY()
        bool _bFire{ false }; ///< 이 상태에 들어서는 프레임에 한 발 쏜다
        PROPERTY()
        bool _bAttack{ false }; ///< 이 상태 동안 근접 판정이 켜져 있다
    };
} // namespace sw

namespace sw
{
    /** @brief 보스 패턴의 단계 하나(`<Phase below="0.5" start="rage"/>`)입니다. 남은 체력 비율이 `below` 이하로 내려가면 `start` 상태로 갑니다. */
    REFLECT()
    struct ActionPatternPhaseDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _start{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _below{ 0.5f };
    };
} // namespace sw

namespace sw
{
    /** @brief 적 패턴 하나입니다. 상태 목록과 시작 상태를 가집니다. */
    REFLECT()
    struct SW_KIT_API ActionPatternDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string                 _start{}; ///< 상태 목록에 있는 id 여야 한다(참조 표가 본다)
        vector<ActionPatternStateDef> _listState{};
        vector<ActionPatternPhaseDef> _listPhase{}; ///< 자식 `<Phase>`, `below` 가 큰 것부터 적는다

        /** @brief 상태 인덱스를 반환합니다. 없으면 −1 입니다. */
        [[nodiscard]] optional<int32> findStateIndex( const hashed_string& stateID ) const;
    };
} // namespace sw

namespace sw
{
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

    /** @brief 갈림길의 방 하나(`<Room id kind startX startY>`)입니다. 적을 모두 쓰러뜨리면 지난다. */
    REFLECT()
    struct ActionRoomDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _kind{}; ///< 갈림길 노드 종류
        PROPERTY( Required )
        float32 _startX{ 0.0f };
        PROPERTY( Required )
        float32 _startY{ 0.0f };
        PROPERTY()
        hashed_string              _cutscene{};  ///< 들어설 때 보이는 `<Cutscene>` id(비면 없음)
        vector<ActionRoomRowDef>   _listRow{};   ///< 자식 `<Row>`, 위 줄부터
        vector<ActionRoomEnemyDef> _listEnemy{}; ///< 자식 `<Enemy>`
    };

    /** @brief 컷신의 색 하나(`<Ink key="r" color="0.9,0.2,0.2,1"/>`)입니다. */
    REFLECT()
    struct ActionCutsceneInkDef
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
        Duration                 _time{ Duration::fromSeconds( 1 ) };
        vector<ActionRoomRowDef> _listRow{};
    };

    /** @brief 도트 컷신(`<Cutscene id>`)입니다. 그림은 데이터의 글자 격자라 새 에셋이 없다(상용 엔진의 시퀀서 자리를 이 키트의 상자 그리기에 맞춘 것). */
    REFLECT()
    struct SW_KIT_API ActionCutsceneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string                  _id{};
        vector<ActionCutsceneInkDef>   _listInk{};
        vector<ActionCutscenePanelDef> _listPanel{};

        /** @brief 시작에서 @p elapsed 초 뒤에 보이는 그림 번호입니다. 다 지났으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findPanelIndex( float32 elapsed ) const;
        /** @brief 글자 @p key 의 잉크입니다. 없으면(빈 점) nullptr 입니다. */
        const ActionCutsceneInkDef* findInk( utf8 key ) const;
    };

    /** @brief 주문의 맞는 범위입니다. */
    ENUM()
    enum class ActionSpellKind : uint8
    {
        Bolt = 0, ///< 눈앞의 가장 가까운 적 하나
        Nova      ///< 범위 안의 적 모두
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
        ActionSpellKind _kind{ ActionSpellKind::Bolt };
        PROPERTY( Required, Min = 1 )
        int32 _damage{ 1 };
        PROPERTY( Required, Min = 0 )
        int32 _mana{ 1 };
        PROPERTY( Required, Min = 0.5 )
        float32 _range{ 6.0f };
    };

    /**
     * @brief 방 갈림길을 도는 판(`<Rogue>`)의 규칙입니다. 자식 `<Node>` · `<Floor>` 는 `RunMap` 의 것이다.
     * @details 판마다 `combos` · `spells` 에서 하나씩 뽑는다(Have a Nice Death 의 망토 무기 · 주문 조합).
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
        PROPERTY( Name = "floors", Min = 2 )
        int32 _floorCount{ 2 };
        PROPERTY( Name = "columns", Min = 1 )
        int32 _columnCount{ 1 };
        PROPERTY( Name = "paths", Min = 1 )
        int32                     _pathCount{ 1 };
        vector<RunNodeRule>       _listNodeRule{};
        vector<RunForcedFloorDef> _listForcedFloor{};

        /** @brief 이 판의 갈림길 설정입니다(음수 층 번호는 끝에서 센다). */
        RunMapRules buildMapRules() const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class ActionPlatformerCatalog
     * @brief 다음 형식의 XML 을 읽는 카탈로그입니다. `<ActionPlatformer><Grading time="1" hits="1" collect="1"><Grade id="S" min="90"/></Grading><Body glideFallSpeed="2" .../>
     *        <Defense reflectRadius="1.5" reflectSpeed="1.5" reflectDamage="2" reflectTime="0.133"><Cue kind="Parried" hitstop="0.1"/></Defense>
     *        <Stage id="1-1" name="Rooftops" parTime="90" lives="3" hitTolerance="5" checkpoints="cp1,cp2" secrets="gem1,gem2"><Respawn><Policy kind="LastCheckpoint"/></Respawn></Stage>
     *        <Combo id="sword" moves="slash1,slash2,slash3"/>
     *        <Pattern id="gunner" start="patrol"><State id="patrol" frames="90" next="aim" onNear="aim" near="5" moveX="1"/>
     *        <State id="aim" frames="20" next="shoot"/><State id="shoot" frames="1" next="patrol" fire="true" fireSpeed="9"/></Pattern></ActionPlatformer>`
     * @details `<Grading>` 과 등급 하나 이상, 몸의 움직임 규칙 `<Motor runSpeed="7" .../>`(모든 칸 필수, 감사 K-4)는 반드시 적는다(없으면 읽기 실패다). 스키마를 어긴 원소는 넣지 않고 오류로 남긴다.
     *          패턴의 시작 · 이어지는 상태 이름은 참조 표(`datacatalogreferences.xml` 의 `ActionPlatformer` 줄 — 같은 패턴 안)가 보고, 틀리면 읽기와 쿠킹이 실패한다.
     */
    class SW_KIT_API ActionPlatformerCatalog : public XMLCatalog<ActionPlatformerCatalog>
    {
        friend class XMLCatalog<ActionPlatformerCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.actionplatformer.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "ActionPlatformerCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<ActionPlatformerCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".actionplatformer.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `ActionPlatformerCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.actionplatformer.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        ActionPlatformerCatalog();

        const ActionStageDef*    findStage( const hashed_string& id ) const { return _stageCatalog.find( id ); }
        const ActionComboDef*    findCombo( const hashed_string& id ) const { return _comboCatalog.find( id ); }
        const ActionPatternDef*  findPattern( const hashed_string& id ) const { return _patternCatalog.find( id ); }
        const ActionCutsceneDef* findCutscene( const hashed_string& id ) const { return _cutsceneCatalog.find( id ); }
        const ActionSpellDef*    findSpell( const hashed_string& id ) const { return _spellCatalog.find( id ); }
        const ActionRogueDef*    findRogue( const hashed_string& id ) const { return _rogueCatalog.find( id ); }
        /** @brief 종류 @p kind 의 방 중 @p variant 번째(방 수로 돌린다)입니다. 그 종류의 방이 없으면 nullptr 입니다. */
        const ActionRoomDef*      findRoom( const hashed_string& kind, int32 variant ) const;
        const ActionGradingRules& getGrading() const { return _grading; }
        const ActionBodyDef&      getBodySettings() const { return _bodySettings; }
        const ActionHookDef&      getHookSettings() const { return _hook; }
        /** @brief 몸의 움직임 규칙(`<Motor>`)입니다. 로드에 성공한 카탈로그는 반드시 한 줄을 가진다. */
        const PlatformerSettings& getMotorSettings() const { return _motorSettings; }
        const DefenseRules&       getDefenseRules() const { return _defense; }
        DefenseRules&             getDefenseRules() { return _defense; }

    private:
        static constexpr const utf8* kXMLRootName = "ActionPlatformer"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadGrading( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStage( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCombo( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPattern( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadDefense( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadHook( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRoom( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSpell( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCutscene( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRogue( const XMLNode& node, ValidationContext& context );
        /** @brief `<Rogue>` 가 적은 콤보 · 주문 · 방 종류가 모두 있는지 봅니다(파일 순서와 상관없이 다 읽은 뒤에). */
        [[nodiscard]] bool validateRogues( ValidationContext& context ) const;
        /** @brief `<Motor>` 한 줄을 읽습니다. 칸이 빠졌거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool loadMotor( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<ActionStageDef>    _stageCatalog;
        GameCatalog<ActionComboDef>    _comboCatalog;
        GameCatalog<ActionPatternDef>  _patternCatalog;
        GameCatalog<ActionRoomDef>     _roomCatalog;
        GameCatalog<ActionSpellDef>    _spellCatalog;
        GameCatalog<ActionCutsceneDef> _cutsceneCatalog;
        GameCatalog<ActionRogueDef>    _rogueCatalog;
        ActionGradingRules             _grading;
        ActionBodyDef                  _bodySettings;
        ActionHookDef                  _hook;
        DefenseRules                   _defense;
        PlatformerSettings             _motorSettings;
        int32                          _motorCount; ///< 읽은 `<Motor>` 줄 수(1 이상이어야 로드가 성공한다)
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ActionPlatformerCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, ActionPlatformerCatalog );
} // namespace sw
