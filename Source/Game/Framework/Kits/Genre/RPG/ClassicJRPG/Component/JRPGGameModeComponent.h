/**
 * @file JRPGGameModeComponent.h
 * @brief 클래식 JRPG 키트(`Game_ClassicJRPG`)의 디렉터 — 길 하나를 걸어 걸음 조우 전투를 넘고 길 끝의 보스를 이기는 한 판을 진행합니다.
 *        키트의 파티(`JRPGParty`) · 걸음 조우(`JRPGRandomEncounter`) · 전투(`JRPGBattle`)를 씬 데이터로 열고 명령으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_ClassicJRPG` 의 `JRPGViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          전투는 살아 있는 멤버마다 명령을 하나씩 받는다(`submitCommand`). 판정 창(`_listTimingWindow`)을 적은 판은 마지막 명령 뒤에 타이밍 단계가 열려 공격하는 멤버마다 한 번,
 *          적의 공격에 한 번 누를 때를 받고(`submitTiming`) 라운드를 돌린다. 창이 없는 판은 마지막 명령이 바로 라운드를 돌린다.
 *          쉼터에서는 돈을 내고 쉬며 쓰러진 멤버를 일으키고 전직한다(`submitClassChange`). 장비는 걷는 동안 가방에서 낀다(`submitEquip`). 자동 플레이(`isAutoPlayOn`)도 같은 명령을 쓴다.
 *          장소(`_listPlace`)를 적은 판은 마을 · 던전을 세계 지도로 오간다 — 문에서 지도를 열고(`submitWorldMap`) 장소를 골라 간다(`submitTravel`). 장소마다 걷는 네모와 조우 지역이 다르다.
 *          보스를 이기면 승리, 파티가 모두 쓰러지면 패배다. 판이 끝나면 `_resultHold` 뒤 미니게임을 끝내고(디렉터 계약 ③) 번 돈을 결과 값으로 낸다.
 *          장르 완결 루프 시나리오: `dev/game/automation/classic_jrpg/classic_jrpg_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGBattle.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGStoryProgress.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 클래식 JRPG 판의 진행 단계입니다(감시 값 `JRPG.Phase` 의 수). 승패는 베이스의 결과(`getMatchResult`, 감시 값 `Match.Result`)다. */
    ENUM()
    enum class JRPGGamePhase : uint8
    {
        Explore = 0, ///< 길을 걷는다
        Battle,      ///< 전투 명령을 기다린다
        Timing,      ///< 전투 중 — 타이밍 공격 · 방어의 누름을 받는다
        WorldMap     ///< 세계 지도에서 갈 장소를 고른다(장소를 적은 판만)
    };

    /**
     * @brief 세계 지도의 장소 하나입니다(마을 · 던전). 장소마다 걷는 네모와 조우 지역이 다르고, 문에서 세계 지도를 열어 다른 장소로 갑니다.
     * @details 쉼터 · 목표 · 던전 문 · NPC 는 판의 자리 그대로다 — 그 자리가 든 장소에서만 닿는다. 장소를 더하는 곳은 판의 `_listPlace` 한 줄이다.
     */
    REFLECT()
    struct SW_KIT_API JRPGPlaceDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Meta = "Localizable" )
        string _name{}; ///< 세계 지도 · HUD 에 보이는 이름(현지화 키 · 원문)
        PROPERTY()
        CatalogKey<JRPGAreaDef> _area{}; ///< 걸음 조우 지역. 비면 조우가 없다(마을)
        PROPERTY()
        float2 _min{ 0.0f, 0.0f }; ///< 걷는 네모의 낮은 모서리(절대 땅 자리 X, Z)
        PROPERTY()
        float2 _max{ 0.0f, 0.0f }; ///< 걷는 네모의 높은 모서리
        PROPERTY()
        float2 _arrival{ 0.0f, 0.0f }; ///< 세계 지도에서 골라 왔을 때(첫 장소는 판을 열 때) 서는 자리
        PROPERTY()
        float2 _gate{ 0.0f, 0.0f }; ///< 세계 지도를 여는 문의 자리
        PROPERTY()
        float2 _mapPosition{ 0.0f, 0.0f }; ///< 세계 지도 판 위에서 이 장소의 표식이 서는 자리(절대 땅 자리)
    };

    /** @brief 챕터 하나의 끝에서 기다리는 보스입니다. 챕터 id 는 `StoryRules` 의 것입니다. */
    REFLECT()
    struct SW_KIT_API JRPGChapterDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        vector<CatalogKey<JRPGEnemyDef>> _listBoss{};
    };

    /** @brief 길가의 사람 하나입니다. 겨루기 상대(`_duelEnemy`)나 캐묻기 보상(`_item` · `_gold`)을 적은 커맨드만 받고, 한 번 끝내면 사라진다. */
    REFLECT()
    struct SW_KIT_API JRPGFieldNPCDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        float2 _position{ 0.0f, 0.0f };
        PROPERTY()
        CatalogKey<JRPGEnemyDef> _duelEnemy{};
        PROPERTY()
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 0 )
        int32 _gold{ 0 };
        PROPERTY( Meta = "Localizable" )
        string _line{}; ///< 커맨드를 끝낼 때 HUD 에 보이는 글(현지화 키 · 원문)

        /** @brief @p command 를 받는지입니다. */
        bool supports( JRPGFieldCommand command ) const
        {
            if ( command == JRPGFieldCommand::Challenge )
                return _duelEnemy.empty() == false;
            return command == JRPGFieldCommand::Ask && ( _item.empty() == false || _gold > 0 );
        }
    };

    /** @brief 파티 대화 하나의 글입니다. id 는 `StoryRules::_listChat` 의 것입니다. */
    REFLECT()
    struct SW_KIT_API JRPGChatLineDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Meta = "Localizable" )
        string _line{};
    };

    /**
     * @brief 판이 열린 동안의 규칙 상태 셋(파티 · 걸음 조우 · 전투)입니다. 같은 카탈로그로 한꺼번에 만들어진다.
     * @details 카탈로그 없는 규칙 상태가 형식으로 없다: 셋은 기본 생성자가 없고 디렉터는 판을 열 때 이 묶음을 `optional` 로 쥔다(없으면 열리지 않은 판).
     *          열기 전 값은 디렉터의 `find…` 가 빈 값으로 답하고, 상태 참조(`getParty` 등)는 열린 판에서만 부른다(상용 엔진의 "월드가 있어야 게임 상태가 있다" 와 같다).
     *          전투의 파티 연결은 이 묶음이 옮겨진 뒤에 맺는다(`JRPGBattle::linkParty`).
     */
    struct SW_KIT_API JRPGGameState
    {
        JRPGParty           _party;
        JRPGRandomEncounter _walker;
        JRPGBattle          _battle;

        JRPGGameState( JRPGParty&& party, JRPGRandomEncounter&& walker, JRPGBattle&& battle )
            : _party{ std::move( party ) }
            , _walker{ std::move( walker ) }
            , _battle{ std::move( battle ) }
        {
        }
    };

    /**
     * @class JRPGGameModeComponent
     * @brief 걷기(걸음 조우) ↔ 전투(멤버마다 명령 하나) → 길 끝의 보스 → 승리 · 패배를 명령으로 진행합니다.
     */
    REFLECT( Category = "ClassicJRPG", DisplayName = "JRPG Game Mode", Tooltip = "Runs one ClassicJRPG trail: step encounters, round battles from commands and the boss at the end" )
    class SW_KIT_API JRPGGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit JRPGGameModeComponent( GameObject& owner );
        ~JRPGGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 걷는 축을 넘깁니다. 다음 걸음이 쓰고 마지막 값으로 덮습니다. 걷는 단계가 아니면 받지 않고 false 입니다. */
        [[nodiscard]] bool submitMove( float2 move );
        /**
         * @brief 명령을 기다리는 멤버(`findCommandMember`)의 이번 라운드 명령을 정합니다. 살아 있는 마지막 멤버의 명령이면 라운드를 돌립니다.
         * @return 명령을 기다리지 않거나 쓸 수 없는 명령(MP 부족, 모르는 주문, 없는 대상)이면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool submitCommand( const JRPGCommand& command );
        /** @brief 이번 전투에서 도망칩니다. 전투 중이 아니거나 보스전이면 false 입니다. 도망에 실패하면 적만 움직이고 true 입니다(명령은 썼다). */
        [[nodiscard]] bool submitFlee();
        /** @brief 쉼터에서 쉽니다 — 쓰러진 멤버를 일으키고(멤버마다 교회 값) 모두 회복합니다(여관 값). 쉼터 밖이거나 돈이 모자라면 false 입니다. */
        [[nodiscard]] bool submitRest();
        /**
         * @brief 타이밍 단계의 지금 누를 때에 누릅니다. 공격 차례면 추가 타격, 막기 차례면 피해 줄이기를 노린다. 타이밍 단계가 아니면 false 입니다.
         * @param response 연속 공격 차례에 무엇으로 받는지입니다. 다른 차례는 보지 않는다.
         */
        [[nodiscard]] bool submitTiming( JRPGDefenseResponse response = JRPGDefenseResponse::Parry );
        /** @brief 걷는 동안 가방의 장비 하나를 그것을 받는 빈 칸이 있는 첫 멤버에게 낍니다. 낄 것이 없거나 걷는 단계가 아니면 false 입니다. */
        [[nodiscard]] bool submitEquip();
        /** @brief 쉼터에서 @p memberIndex 를 쉼터의 직업(`_restClass`)으로 바꿉니다. 쉼터 밖이거나 레벨 · 아이템이 모자라면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool submitClassChange( int32 memberIndex );
        /**
         * @brief 명령을 기다리는 멤버가 이 판의 합동기(`_combo`)를 @p target 번 적에게 씁니다. 합동기는 참여 멤버의 이번 라운드 행동을 대신하므로(`JRPGBattle::resolveRound`),
         *        이어서 명령을 기다리는 참여 멤버의 차례는 빈 명령으로 넘깁니다. 합동기가 없거나 콤보 포인트가 모자라거나 참여 멤버가 쓰러졌으면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool submitCombo( int32 target );
        /** @brief 명령을 기다리는 멤버가 부스트 점수 @p boost 를 써 @p target 번 적을 칩니다. 점수가 모자라면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.boost", Tooltip = "Attack the given enemy spending boost points" ) bool submitBoostAttack( int32 target, int32 boost );
        /** @brief 명령을 기다리는 멤버가 @p target 번 적을 조준 사격합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.shot", Tooltip = "Aimed shot at the given enemy (costs one boost point)" ) bool submitShot( int32 target );
        /** @brief 게이지가 찬 @p memberIndex 가 차례를 쓰지 않고 궁극기를 씁니다. 명령을 고르던 자리는 그대로입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.ultimate", Tooltip = "Fire the ultimate of a member whose gauge is full" ) bool submitUltimate( int32 memberIndex, int32 target );
        /** @brief 명령을 기다리는 멤버가 모은 직업 자원을 모두 쓰는 기술(`resource` 주문)을 @p target 번 적에게 씁니다. 없거나 자원이 모자라면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.skill", Tooltip = "Cast the resource technique of the awaited member" ) bool submitSkill( int32 target );

        // ---- 부직업 · 패시브 ----
        /** @brief 쉼터에서 @p memberIndex 의 부직업을 다음 후보(영웅 직업 · 쉼터 직업 차례)로 바꿉니다. 조건을 채운 후보가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.subJob", Tooltip = "Give a member the next eligible sub job at the inn" ) bool submitSubJob( int32 memberIndex );
        /** @brief 걷는 동안 배운 패시브를 비용 상한 안에서 모두 끼웁니다. 새로 끼운 것이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.equipPassive", Tooltip = "Equip every learned passive that fits the budget" ) bool submitEquipPassive();
        /** @brief 영구히 배운 패시브의 수(멤버 모두 합)입니다. */
        FUNCTION( Watch = "JRPG.LearnedPassives", Tooltip = "Passives the party learned for good" )
        int32 getLearnedPassiveCount() const;
        /** @brief 끼운 패시브의 수(멤버 모두 합)입니다. */
        FUNCTION( Watch = "JRPG.EquippedPassives", Tooltip = "Learned passives equipped by the party" )
        int32 getEquippedPassiveCount() const;
        /** @brief 부직업이 있는 멤버의 수입니다. */
        FUNCTION( Watch = "JRPG.SubJobs", Tooltip = "Party members with a sub job" )
        int32 getSubJobCount() const;
        /** @brief 맨 앞 멤버의 직업 자원입니다. 열린 판에서만 부른다. */
        int32 getLeaderResource() const { return getBattle().getResource( 0 ); }
        FUNCTION( Watch = "JRPG.LeaderResource", Tooltip = "Class resource of the first party member in the current or last battle" )
        optional<int32> findLeaderResource() const { return _run.transformWith( *this, &JRPGGameModeComponent::getLeaderResource ); }

        // ---- 챕터 · 인스턴스 던전 ----
        /** @brief 걷는 동안 조종하는 주인공을 바꿉니다. 챕터는 주인공마다 따로 남고, 길 끝의 보스는 그 주인공의 다음 챕터가 정합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.hero", Tooltip = "Switch the story hero whose chapter the trail plays" ) bool submitHero( const hashed_string& heroID );
        /** @brief 다음 주인공으로 바꿉니다(입력용). 주인공이 둘보다 적으면 false 입니다. */
        [[nodiscard]] bool submitNextHero();
        /** @brief 던전 문 앞에서 입장 횟수 하나를 써 던전 전투를 엽니다. 횟수가 없거나 문 앞이 아니면 false 입니다. */
        [[nodiscard]] bool submitDungeon();
        /** @brief 저장한 챕터 · 입장 기록을 지웁니다(시나리오 · 테스트가 처음 상태에서 시작하게). */
        FUNCTION( DevCommand = "jrpg.resetStory", Tooltip = "Erase the saved hero chapters and dungeon entries" )
        void resetStory();
        /** @brief 조종하는 주인공이 마친 챕터 수입니다. 챕터 규칙이 없으면 0 입니다. */
        FUNCTION( Watch = "JRPG.Chapters", Tooltip = "Chapters the current story hero finished" )
        int32 getHeroChapters() const { return _progress._roster.getCompletedCount( _progress._roster.getCurrent() ); }
        /** @brief 챕터 규칙의 주인공 목록에서 조종하는 주인공의 번호입니다. 없으면 -1 입니다. */
        FUNCTION( Watch = "JRPG.StoryHero", Tooltip = "Index of the current story hero (-1 = no story)" )
        int32 getStoryHeroIndex() const;
        FUNCTION( Watch = "JRPG.DungeonEntries", Tooltip = "Dungeon entries left in this period" )
        int32 getDungeonEntries() const;

        // ---- 세계 지도 ----
        /** @brief 지금 장소의 문 앞에서 세계 지도를 엽니다. 열려 있으면 고르지 않고 닫아 걷던 자리로 돌아옵니다. 장소가 없는 판이거나 문 밖이면 false 입니다. */
        [[nodiscard]] bool submitWorldMap();
        /** @brief 세계 지도에서 @p placeID 로 갑니다 — 그 장소의 도착 자리에 서고 조우 거리를 처음부터 셉니다. 지도가 닫혀 있거나 모르는 장소 · 지금 있는 장소면 false 입니다. */
        [[nodiscard]] bool          submitTravel( const hashed_string& placeID );
        const vector<JRPGPlaceDef>& getPlaceList() const { return _listPlace; }
        /** @brief 지금 있는 장소입니다. 장소가 없는 판이면 nullptr 입니다. */
        const JRPGPlaceDef* findPlace() const;
        /** @brief 장소 목록에서 지금 있는 장소의 번호입니다. 장소가 없는 판이면 -1 입니다. */
        FUNCTION( Watch = "JRPG.Place", Tooltip = "Index of the place the party is in (-1 = a trail without places)" )
        int32 getPlaceIndex() const;
        /** @brief 지금 장소의 문 앞이면 true 입니다. */
        bool isNearGate() const;

        // ---- 필드 커맨드 · 파티 대화 ----
        /** @brief 반지름 안의 가장 가까운 NPC 에게 조종하는 주인공의 커맨드(직업의 `_fieldCommand`)를 씁니다. 받는 NPC 가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.field", Tooltip = "Use the story hero's field command on the nearest NPC" ) bool submitFieldCommand();
        /** @brief 쉼터에서 아직 안 본 파티 대화 하나를 봅니다. 볼 것이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "jrpg.partyChat", Tooltip = "Play the next party chat at the inn" ) bool submitPartyChat();
        /** @brief 커맨드를 끝낸 NPC 수입니다. */
        FUNCTION( Watch = "JRPG.FieldDone", Tooltip = "NPCs whose field command is finished" )
        int32                          getFieldDoneCount() const { return static_cast<int32>( _progress._listNPCDone.size() ); }
        const vector<JRPGFieldNPCDef>& getNPCList() const { return _listNPC; }
        bool                           isNPCDone( const hashed_string& npcID ) const;
        /** @brief 마지막 필드 커맨드 · 파티 대화의 글입니다. 전투가 열리면 비운다. */
        const string& getMessage() const { return _message; }

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const JRPGCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 파티 · 전투 참조는 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireRun`). */
        const JRPGParty&  getParty() const { return requireRun()._party; }
        const JRPGBattle& getBattle() const { return requireRun()._battle; }
        /** @brief 전투 중(명령 · 타이밍)이면 true 입니다. */
        bool isInBattle() const { return _phase == JRPGGamePhase::Battle || _phase == JRPGGamePhase::Timing; }
        /** @brief 판이 열렸고 자동 플레이가 아니라 플레이어의 명령을 받으면 true 입니다. */
        bool isAcceptingInput() const override { return isMatchInProgress() && isAutoPlayOn() == false; }
        FUNCTION( Watch = "JRPG.Phase", Tooltip = "JRPGGamePhase name of the JRPG game" )
        JRPGGamePhase getPhase() const { return _phase; }
        /** @brief 명령을 기다리는 멤버 번호입니다. 전투 중이 아니면 비어 있습니다. */
        [[nodiscard]] optional<int32> findCommandMember() const;
        /** @brief 명령을 기다리는 멤버 번호입니다(감시 값). 기다리지 않으면 -1 입니다. */
        FUNCTION( Watch = "JRPG.CommandMember", Tooltip = "Party member whose battle command is awaited (-1 = none)" )
        int32 getCommandMember() const;
        /** @brief 지금 전투에서 살아 있는 적 수입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "JRPG.EnemiesAlive", Tooltip = "Living enemies of the current battle (0 outside a battle)" )
        int32 getEnemiesAlive() const;
        /** @brief 열린 판에서만 부른다. 열기 전에도 읽는 곳은 `findBattleRound` 다. */
        int32 getBattleRound() const { return getBattle().getRound(); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(전투가 아직 없다). */
        FUNCTION( Watch = "JRPG.BattleRound", Tooltip = "Rounds resolved in the current or last battle" )
        optional<int32> findBattleRound() const { return _run.transformWith( *this, &JRPGGameModeComponent::getBattleRound ); }
        /** @brief 타이밍 단계의 차례(멤버 번호, 멤버 수와 같으면 막기, 그 뒤는 연속 공격의 타)입니다(감시 값). 타이밍 단계가 아니면 -1 입니다. */
        FUNCTION( Watch = "JRPG.TimingStep", Tooltip = "Timed swing awaited (member index, member count = block, above = enemy combo hit, -1 = none)" )
        int32 getTimingStep() const;
        /** @brief 누를 때까지의 비율입니다(1 이면 지금 누른다). */
        float32 computeTimingRatio() const;
        /** @brief 맨 앞 멤버의 공격력(힘 + 장비)입니다. 열린 판에서만 부른다. */
        int32 getLeaderAttack() const { return getParty().computeAttack( 0 ); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "JRPG.LeaderAttack", Tooltip = "Attack of the first party member (strength and gear)" )
        optional<int32> findLeaderAttack() const { return _run.transformWith( *this, &JRPGGameModeComponent::getLeaderAttack ); }
        /** @brief 이 판에서 전직한 수입니다. */
        int32 getClassChangeCount() const { return _classChangeCount; }
        /** @brief 맨 앞 멤버의 부스트 점수입니다. 열린 판에서만 부른다. */
        int32 getLeaderBoostPoint() const { return getBattle().getBoostPoint( 0 ); }
        FUNCTION( Watch = "JRPG.LeaderBoostPoint", Tooltip = "Boost points of the first party member in the current or last battle" )
        optional<int32> findLeaderBoostPoint() const { return _run.transformWith( *this, &JRPGGameModeComponent::getLeaderBoostPoint ); }
        FUNCTION( Watch = "JRPG.ComboPoints", Tooltip = "Combo points gathered in the current or last battle" )
        optional<int32> findComboPoints() const
        {
            return _run.transformWith( *this, []( const JRPGGameModeComponent& mode )
            { return mode.getBattle().getComboPoints(); } );
        }
        FUNCTION( Watch = "JRPG.Gold", Tooltip = "Gold held by the party" )
        int32 getGold() const;
        /** @brief 파티 맨 앞 멤버의 HP · 경험치입니다. 열린 판에서만 부른다(열린 판의 파티는 비지 않는다). */
        int32 getLeaderHP() const;
        int32 getLeaderXP() const;
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "JRPG.LeaderHP", Tooltip = "HP of the first party member" )
        optional<int32> findLeaderHP() const { return _run.transformWith( *this, &JRPGGameModeComponent::getLeaderHP ); }
        FUNCTION( Watch = "JRPG.LeaderXP", Tooltip = "Experience of the first party member" )
        optional<int32>  findLeaderXP() const { return _run.transformWith( *this, &JRPGGameModeComponent::getLeaderXP ); }
        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        AbsolutePosition getGoalPosition() const { return AbsolutePosition::fromGround( _goalPosition ); }
        AbsolutePosition getRestPosition() const { return AbsolutePosition::fromGround( _restPosition ); }
        FUNCTION( Watch = "JRPG.PlayerX", Tooltip = "Absolute ground-plane X (m) of the party" )
        float32 getPlayerX() const { return _playerPosition._x; }
        /** @brief 쉼터를 쓸 수 있는 거리 안이면 true 입니다. */
        bool isNearRest() const { return isNear( _restPosition ); }

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;
        /** @brief 번 돈(지갑 - 시작 돈 - 이 판의 필드 커맨드 돈)을 냅니다. 패배한 판은 내지 않습니다. 필드 커맨드 돈은 계정에 한 번뿐이라 승패와 무관하게 지금까지의 합으로 냅니다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 타이밍 단계에서 받은 누름을 전투에 답합니다(라운드를 돌리는 동안만 산다). */
        class TimingInput;

        /** @brief 열린 판의 규칙 상태입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const JRPGGameState& requireRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        JRPGGameState&       requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }

        /** @brief 씬 데이터(영웅 · 지역 · 보스)를 카탈로그로 봅니다. 모르는 id 가 있거나 비었으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateSetup() const;
        /** @brief 가방을 열고 씬 데이터의 영웅으로 파티를 만듭니다. 못 만들면 오류를 남기고 빈 값입니다. */
        [[nodiscard]] optional<JRPGParty> makeParty();
        /** @brief 챕터 · 던전 데이터를 봅니다. 모르는 주인공 · 챕터 · 적이거나 던전 횟수 규칙이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateStory() const;
        /** @brief 장소 데이터를 봅니다. id 가 비었거나 겹치거나, 모르는 조우 지역이거나, 도착 자리 · 문이 걷는 네모 밖이거나, 목표가 어느 장소에도 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validatePlaces() const;
        /** @brief 지금 걷는 설정입니다 — 장소가 있는 판은 그 장소의 네모, 없는 판은 `_walkSettings` 그대로입니다. */
        GroundWalkSettings makeWalkSettings() const;
        /** @brief 목표 자리가 든 장소입니다. 장소가 없는 판이면 nullptr 입니다(있는 판은 `validatePlaces` 가 있음을 보았다). */
        const JRPGPlaceDef* findGoalPlace() const;
        /** @brief 계정 진행 파일을 읽고 오늘 날짜로 맞춥니다. 파일이 없으면 처음 상태입니다. */
        void openProgress();
        /** @brief 조종하는 주인공이 없으면 목록의 첫 주인공으로 두고, 던전 입장 횟수를 오늘 날짜로 맞춥니다. */
        void prepareProgress();
        void saveProgress() const;
        void advanceDungeonDay();
        /** @brief @p npc 의 커맨드를 끝냅니다: 진행에 적고 글을 보인다. */
        void finishFieldCommand( const JRPGFieldNPCDef& npc );
        /** @brief 카탈로그의 패시브 표에 이 판의 비용 상한을 얹은 것입니다. */
        PassiveRules makePassiveRules() const;
        /** @brief 진행에 끼워 둔 패시브를 파티 멤버에게 옮깁니다. 카탈로그에서 빠진 id 는 옮기지 않는다. */
        void applyPassive();
        /** @brief 이긴 전투 하나를 패시브 숙련에 셉니다. */
        void trainPassive();
        /** @brief 길 끝의 보스입니다. 챕터 규칙이 있으면 조종 주인공의 다음 챕터(다 마쳤으면 마지막 챕터)의 것입니다. */
        const vector<CatalogKey<JRPGEnemyDef>>& findTrailBoss() const;
        bool                                    isNear( const float2& target ) const;
        void                                    updateExplore( float32 deltaTime );
        /** @brief 자동 플레이 — 장비를 끼고, 쉼터를 지나며 쉬고, 길 끝으로 걷고, 첫 산 적을 공격하고, 누를 때에 누릅니다. */
        void updateAutoPlay();
        /** @brief 가방에서 지금 낄 수 있는 첫 장비(가방 칸)와 낄 멤버입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetNextGear( int32& outMemberIndex, int32& outBagSlot ) const;
        /** @brief 멤버의 이번 라운드 명령이 타이밍 공격이면 true 입니다. 멤버 수와 같은 차례(막기)와 연속 공격의 타는 늘 true 입니다. */
        bool isTimingStep( int32 step ) const;
        /** @brief 타이밍 차례 수입니다(멤버마다의 공격 + 막기 + 산 적의 가장 긴 연속 공격). */
        int32 computeTimingStepCount() const;
        /** @brief @p firstStep 부터 다음 누를 때로 갑니다. 남지 않았으면 라운드를 돌립니다. */
        void advanceTiming( int32 firstStep );
        void updateTiming( float32 deltaTime );
        void resolveRound();
        /** @brief 적 무리로 전투를 열고 첫 멤버의 명령을 기다립니다. */
        void startBattle( const vector<hashed_string>& listEnemyID, bool bBoss );
        /** @brief @p firstMember 부터 살아 있는 첫 멤버입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findLivingMember( int32 firstMember ) const;
        /** @brief 전투 알림의 소리를 쌓습니다 — 멤버의 공격 · 주문은 직업 · 주문 표의 소리, 나머지는 이 판의 이벤트다. */
        void queueBattleSound( const JRPGBattleEvent& event );
        /** @brief 라운드 뒤: 알림을 로그로 내고 승패를 정합니다. */
        void settleBattle();
        /** @brief 파티가 낸 알림(레벨 · 배움 · 전직 · 휴식)을 소리와 로그로 알립니다. 파티를 바꾼 명령과 전투 뒤에 부릅니다. */
        void reportPartyEvents();
        /** @brief 판을 @p result(`Win` · `Lose`)로 끝내고 결과를 보여 주는 시간을 셉니다. */
        void finishGame( MatchResult result );

    private:
        PROPERTY( Category = "Party", DisplayName = "Heroes", Tooltip = "Class ids (catalog) of the party, one member each" )
        vector<CatalogKey<JRPGClassDef>> _listHero{};
        PROPERTY( Category = "Trail", DisplayName = "Area", Tooltip = "Encounter area (catalog) rolled on every step" )
        CatalogKey<JRPGAreaDef> _area{};
        PROPERTY( Category = "Trail", DisplayName = "Boss", Tooltip = "Enemy ids (catalog) waiting at the goal" )
        vector<CatalogKey<JRPGEnemyDef>> _listBoss{};
        PROPERTY( Category = "Story", DisplayName = "Story", Tooltip = "Chapters of each hero (class id); empty = every trail ends at Boss" )
        StoryRules _storyRules{};
        PROPERTY( Category = "Story", DisplayName = "Chapter Bosses", Tooltip = "Boss waiting at the goal for each story chapter" )
        vector<JRPGChapterDef> _listChapter{};
        // 키트를 같이 쓰는 게임은 제 이름을 적는다 — 한 파일을 나눠 쓰면 다른 게임의 조종 주인공 · 끝낸 NPC · 던전 횟수가 이 판에 들어온다
        PROPERTY( Category = "Story", DisplayName = "Progress File", Tooltip = "Account progress file of this game (chapters, dungeon entries, finished NPCs, passives); also the claim name of the field command gold" )
        string _progressFile{ "classic_jrpg.story" };
        PROPERTY( Category = "Dungeon", DisplayName = "Dungeon Enemies", Tooltip = "Enemy ids of the instance dungeon; empty = no dungeon gate" )
        vector<CatalogKey<JRPGEnemyDef>> _listDungeon{};
        PROPERTY( Category = "Dungeon", DisplayName = "Dungeon Gate", Tooltip = "Absolute ground-plane position (X, Z) of the dungeon gate" )
        float2 _dungeonPosition{ 0.0f, -2.0f };
        PROPERTY( Category = "Dungeon", DisplayName = "Entry Rules", Tooltip = "Allowance 'jrpg_dungeon' limits how often the dungeon opens in a day or week" )
        PeriodicProgressRules _dungeonRules{};
        PROPERTY( Category = "Story", DisplayName = "Party Chat Lines", Tooltip = "Text of each party chat of Story" )
        vector<JRPGChatLineDef> _listChatLine{};
        PROPERTY( Category = "Trail", DisplayName = "NPCs", Tooltip = "People on the trail that answer a field command" )
        vector<JRPGFieldNPCDef> _listNPC{};
        PROPERTY( Category = "Trail", DisplayName = "Start", Tooltip = "Absolute ground-plane position (X, Z) the party starts at" )
        float2 _startPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Trail", DisplayName = "Goal", Tooltip = "Absolute ground-plane position (X, Z) of the boss" )
        float2 _goalPosition{ 12.0f, 0.0f };
        PROPERTY( Category = "Trail", DisplayName = "Rest", Tooltip = "Absolute ground-plane position (X, Z) of the inn" )
        float2 _restPosition{ 0.0f, 2.0f };
        PROPERTY( Category = "Trail", DisplayName = "Walk", Tooltip = "Speed, body radius and the ground-plane box the party can walk in" )
        GroundWalkSettings _walkSettings{
            {-2.0f, -3.0f},
            {14.0f,  3.0f}
        };
        PROPERTY( Category = "Trail", DisplayName = "Use Radius", Tooltip = "Distance at which the inn and the boss react", Min = 0.1, Units = m )
        float32 _useRadius{ 1.0f };
        PROPERTY( Category = "Trail", DisplayName = "Step Length", Tooltip = "Distance walked per encounter step", Min = 0.1, Units = m )
        float32 _stepLength{ 1.0f };
        PROPERTY( Category = "World Map", DisplayName = "Places", Tooltip = "Places of the world map, the party starts in the first; empty = one trail that uses Area, Start and the Walk box" )
        vector<JRPGPlaceDef> _listPlace{};
        PROPERTY( Category = "Battle", DisplayName = "Element Chart", Tooltip = "Affinity table that decides enemy weakness and resistance (required)" )
        AssetRef<ElementChart> _elementChart;
        PROPERTY( Category = "Battle", DisplayName = "Battle Settings" )
        JRPGBattleRules _battleSettings{};
        PROPERTY( Category = "Timing", DisplayName = "Timing Windows", Tooltip = "Windows that count as a timed hit or block; empty = rounds run without timing" )
        vector<TimingWindow> _listTimingWindow{};
        PROPERTY( Category = "Timing", DisplayName = "Timing Target", Tooltip = "Time after a swing starts at which to press", Min = 0.0, Units = s )
        Duration _timingTarget{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Category = "Timing", DisplayName = "Timing Duration", Tooltip = "Time one swing waits for the press", Min = 0.1, Units = s )
        Duration _timingDuration{ Duration::fromMilliseconds( 700 ) };
        PROPERTY( Category = "Battle", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Economy", DisplayName = "Start Gold", Min = 0 )
        int32 _startGold{ 0 };
        PROPERTY( Category = "Economy", DisplayName = "Inn Price", Tooltip = "Gold per living member to rest", Min = 0 )
        int32 _innPrice{ 4 };
        PROPERTY( Category = "Economy", DisplayName = "Revive Price", Tooltip = "Gold per level to revive a fallen member", Min = 0 )
        int32 _revivePrice{ 10 };
        PROPERTY( Category = "Equipment", DisplayName = "Start Items", Tooltip = "Item ids (item catalog) in the bag at the start; gear is equipped from here and a class change may need one" )
        vector<CatalogKey<ItemDef>> _listStartItem{};
        PROPERTY( Category = "Equipment", DisplayName = "Bag Slots", Min = 1 )
        int32 _bagSlotCount{ 8 };
        PROPERTY( Category = "Class", DisplayName = "Rest Class", Tooltip = "Class (catalog) taught at the inn; empty = no class change" )
        CatalogKey<JRPGClassDef> _restClass{};
        PROPERTY( Category = "Class", DisplayName = "Combo", Tooltip = "Combo (catalog) the combo action uses; empty = no combo" )
        CatalogKey<JRPGComboDef> _combo{};
        PROPERTY( Category = "Class", DisplayName = "Class Change Level", Tooltip = "Lowest level that may change class", Min = 1 )
        int32 _classChangeLevel{ JRPGParty::kClassChangeMinLevel };
        PROPERTY( Category = "Class", DisplayName = "Passive Budget", Tooltip = "Cost points a member may spend on learned passives", Min = 0 )
        int32 _passiveBudget{ 6 };
        PROPERTY( Required, Category = "Sound", DisplayName = "JRPGBattleEventKind Sounds", Tooltip = "Sound event per JRPGBattleEventKind; an empty value is silent (every key must be written)" )
        EnumArray<JRPGBattleEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound", Tooltip = "Sound event when an enemy damages the party" )
        hashed_string _hurtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Encounter Sound" )
        hashed_string _encounterSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Heal Sound" )
        hashed_string _healSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Level Up Sound" )
        hashed_string _levelUpSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Equip Sound" )
        hashed_string _equipSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Learned Sound" )
        hashed_string _learnedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Class Change Sound" )
        hashed_string _classChangeSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Rest Sound" )
        hashed_string _restSound;

        BoundAssetRef<JRPGCatalog>  _pCatalog;
        BoundAssetRef<ItemCatalog>  _pItemCatalog;
        BoundAssetRef<ElementChart> _pChart;
        PROPERTY( CustomState )
        optional<Inventory> _bag; ///< 이 판의 가방(파티가 빌린다). 판을 열 때 만든다 — 판이 있으면 가방도 있다
        PROPERTY( Transient )
        TimingJudge _judge; ///< 판정 창(전투가 빌린다). `startGame` 이 설정 창으로 세운다
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 이 판의 돈(파티가 빌린다) — 결과 값으로만 바탕 판에 나간다
        PROPERTY( CustomState )
        optional<JRPGGameState> _run; ///< 비어 있으면 열리지 않은 판이다. `_bag` · `_judge` · `_wallet` 을 빌리므로 그 뒤에 선언한다(먼저 소멸한다)
        PROPERTY( Transient )
        vector<JRPGBattleEvent> _listBattleEvent;
        PROPERTY( Transient )
        vector<JRPGPartyEvent> _listPartyEvent;
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( Transient )
        JRPGStoryProgress _progress{}; ///< 계정 진행 — 씬 상태가 아니라 진행 파일이 정본이다
        PROPERTY( Transient )
        float2 _commandMove; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
        PROPERTY( RuntimeState )
        RateAccumulator _stride{}; ///< 다음 걸음까지 걸은 몫(걸음 단위, 0 이상 1 미만 — 상태 코덱이 밖의 값 · NaN 을 거절한다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _commandMember{ 0 }; ///< 전투 중 명령을 기다리는 멤버
        PROPERTY( RuntimeState, Min = 0 )
        int64 _runFieldGold{ 0 }; ///< 이 판의 지갑에 든 필드 커맨드 돈 — 계정의 합(`JRPGStoryProgress::_fieldGold`)으로 나가므로 번 돈에서 뺀다
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.BattleCount", Tooltip = "Battles opened in this run" )
        int32 _battleCount{ 0 }; ///< 연 전투 수 — 전투마다의 난수 시드가 된다(저장을 거쳐도 같은 전투가 나온다)
        PROPERTY( RuntimeState )
        vector<float32> _listTimingOffset{}; ///< 타이밍 차례마다 누른 시각 - 누를 때(초)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<uint8> _listTimingPressed{}; ///< 그 차례에 눌렀다
        PROPERTY( RuntimeState, Min = 0, Max = 2 )
        vector<uint8> _listTimingResponse{}; ///< 그 차례에 누른 `JRPGDefenseResponse`
        PROPERTY( RuntimeState, Min = 0.0, Watch = "JRPG.TimingElapsed", Tooltip = "Seconds since the awaited swing started" )
        float32 _timingElapsed{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _timingStep{ 0 }; ///< 지금 차례(멤버 번호, 멤버 수와 같으면 막기)
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.TimedCount", Tooltip = "Timed hits and blocks landed in this run" )
        int32 _timedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.CounterCount", Tooltip = "Counterattacks after answering a whole enemy combo in this run" )
        int32 _counterCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.ClassChanges", Tooltip = "Class changes in this run" )
        int32 _classChangeCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.BreakCount", Tooltip = "Enemy shields broken in this run" )
        int32 _breakCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.UltimateCount", Tooltip = "Ultimates fired in this run" )
        int32 _ultimateCount{ 0 };
        PROPERTY( RuntimeState )
        JRPGGamePhase _phase{ JRPGGamePhase::Explore };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBossBattle{ SW_FALSE };
        PROPERTY( RuntimeState )
        hashed_string _duelNPCID{}; ///< 지금 전투가 겨루기면 그 NPC
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.PartyChats", Tooltip = "Party chats played in this run" )
        int32 _chatCount{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _placeID{}; ///< 지금 있는 장소. 장소가 없는 판은 빈 값이다
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.Travels", Tooltip = "World map travels in this run" )
        int32 _travelCount{ 0 };
        PROPERTY( Transient )
        string _message{};

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<JRPGGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
