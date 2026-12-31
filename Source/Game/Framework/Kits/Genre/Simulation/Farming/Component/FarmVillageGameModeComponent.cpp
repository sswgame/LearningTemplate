#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillagerComponent.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/NPCScheduleComponent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGridObstacle.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kFarmVillageStateFormat{ "FVIL" };

        /** @brief 시계의 지금 시각을 0 일 0:00 부터 센 분으로 바꿉니다(일정 시스템의 시간 축). */
        int32 computeAbsoluteMinute( const WorldClock& clock )
        {
            return clock.getDay() * constant::time::kMinutesPerDay + clock.getWholeHour() * constant::time::kMinutesPerHour + clock.getMinute();
        }
    } // namespace

    FarmVillageGameModeComponent::FarmVillageGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _bHasPendingSave{ SW_FALSE }
        , _pCatalog{}
        , _navGrid{}
        , _pathfinder{}
        , _finePathing{ &_navGrid, &_pathfinder, WorldPlane::XZ }
        , _schedule{}
        , _pendingSave{}
        , _listPosition{}
        , _listBodySpeed{}
        , _significancePolicy{}
    {
    }

    FarmVillageGameModeComponent::~FarmVillageGameModeComponent() = default;

    bool FarmVillageGameModeComponent::rebuildNavGrid()
    {
        const bool bNoGrid = _navWidth <= 0 || _navHeight <= 0 || _navCellSize <= 0.0f;
        if ( bNoGrid )
        {
            SW_LOG_ERROR_ID( "FarmVillageGameMode.VillageNavGridNeeds", "[Village] the village nav grid needs _navWidth, _navHeight and _navCellSize - the villagers stay home" );
            return false;
        }
        if ( _navGrid.initialize( _navWidth, _navHeight, _navCellSize, _navOrigin ) == false )
            return false;
        const vector<string_view> listObstacleName = StringUtil::split( string_view{ _navObstacleNames }, ", ", StringUtil::kSplitDropEmpty );
        const GameObjectManager*  pManager         = getOwner().getManager();
        uint32                    blockedCount     = 0;
        vector<const GameObject*> listObstacle;
        for ( const string_view obstacleName : listObstacleName )
        {
            // 장애물 이름이거나 저장소가 번호를 붙인 같은 이름(`Tree_3`)인 오브젝트 — 밑 이름 색인이라 씬을 돌지 않는다.
            pManager->collectGameObjectsByBaseName( obstacleName, listObstacle );
            for ( const GameObject* pObject : listObstacle )
            {
                const RigidBodyComponent* const pBody   = pObject->getComponent<RigidBodyComponent>();
                const bool                      bStatic = pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Static;
                if ( bStatic == false )
                {
                    SW_LOG_ERROR_ID( "FarmVillageGameMode.ObstacleNoStaticBody", "[Village] nav obstacle '%#' has no static rigid body - its size is the body's shape, the villagers stay home", pObject->getName().c_str() );
                    return false;
                }
                blockedCount += NavGridObstacle::blockBody( _navGrid, pManager->getWorldOrigin(), *pBody, _navObstacleClearance );
            }
        }
        SW_LOG_INFO_ID( "FarmVillageGameMode.NavGridXM", "[Village] nav grid %#x%# (%# m cells), %# cell(s) blocked by obstacles", _navWidth, _navHeight, _navCellSize, blockedCount );
        return true;
    }

    bool FarmVillageGameModeComponent::initializeSchedule( const WorldClock& clock )
    {
        ScheduleSimulationRules settings;
        settings._clock = clock.getSettings();
        // 계획은 곧은 선(기본), 화면 안 걸음은 격자 길 — 도착 시각은 계획이 정하므로 격자를 바꿔도 일정이 갈리지 않는다.
        _schedule.setPathing( nullptr, &_finePathing );
        if ( _schedule.initialize( *_pCatalog, settings, computeAbsoluteMinute( clock ) ) == false )
            return false;
        _listPosition.assign( static_cast<size_t>( _schedule.getNPCCount() ), float3{} );
        _listBodySpeed.assign( static_cast<size_t>( _schedule.getNPCCount() ), 0.0f );
        return true;
    }

    void FarmVillageGameModeComponent::showAllNPCs()
    {
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            _schedule.setNPCLOD( npcIndex, ScheduleLOD::Near );
            _listPosition[static_cast<size_t>( npcIndex )] = _schedule.getNPCView( npcIndex )._location._position;
        }
    }

    bool FarmVillageGameModeComponent::talkToVillager( const float3& position )
    {
        const optional<int32> nearest = findNearestVillagerIndex( position );
        if ( nearest.has_value() == false || _schedule.pushInterruption( *nearest, _talkInterrupt ) == false )
            return false;
        const hashed_string npcID = _schedule.getNPCID( *nearest );
        SW_LOG_INFO_ID( "FarmVillageGameMode.Talk", "[Village] %# 에게 말을 걸었다", npcID.c_str() );
        ++_talkCount;
        const GameStateComponent* const pState         = GameStateComponent::findOnOwner( *this );
        ReputationComponent* const      pReputation    = findOnPlayerState<ReputationComponent>();
        const bool                      bHasReputation = pReputation != nullptr && pReputation->isOpen();
        if ( pState != nullptr && bHasReputation )
        {
            const BondResult result = pReputation->requireReputation().performRequired( npcID, BondRules::kTalkActivity, pState->getClock().getDay() );
            SW_LOG_INFO_ID( "FarmVillageGameMode.TalkBond", "[Village] %# 호감 대화: %#", npcID.c_str(), EnumNameCache::getEnumName( result ) );
        }
        return true;
    }

    void FarmVillageGameModeComponent::registerSignificancePolicy( GameObjectManager& manager )
    {
        SignificanceSubsystem::Policy policy{};
        policy._tag         = _villagerTag;
        policy._table       = _villagerSignificance;
        policy._score       = SW_DELEGATE_METHOD( Delegate<float32( const SignificanceScoreInput& )>, &FarmVillageGameModeComponent::computeVillagerScore, this );
        policy._onAssigned  = SW_DELEGATE_METHOD( Delegate<void( SignificanceComponent& )>, &FarmVillageGameModeComponent::applyVillagerSignificance, this );
        _significancePolicy = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( policy );
    }

    float32 FarmVillageGameModeComponent::computeVillagerScore( const SignificanceScoreInput& input ) const
    {
        const FarmVillagerComponent* const pVillager = input._object.getComponent<FarmVillagerComponent>();
        const bool                         bKnown    = pVillager != nullptr && pVillager->getNPCIndex() >= 0 && pVillager->getNPCIndex() < _schedule.getNPCCount();
        // 남은 일정 칸이 없으면 `_phase` 는 계산되지 않는다 — 끼어들기 이름으로 본다
        const bool bInterrupted = bKnown && _schedule.getNPCView( pVillager->getNPCIndex() )._interruption != hashed_string{};
        return bInterrupted ? 0.0f : input._distance;
    }

    void FarmVillageGameModeComponent::applyVillagerSignificance( SignificanceComponent& significance )
    {
        const FarmVillagerComponent* const pVillager = significance.getOwner().getComponent<FarmVillagerComponent>();
        if ( pVillager != nullptr )
            _schedule.setNPCLOD( pVillager->getNPCIndex(), significance.isSimplified() ? ScheduleLOD::Far : ScheduleLOD::Near ); // 같은 단계면 일정이 바로 돌아온다
    }

    bool FarmVillageGameModeComponent::startGame()
    {
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "FarmVillageGameMode.NoOpenSessionStateComponentObject", "[Village] no open GameStateComponent on this object (put the village game mode after the farm game mode) - the villagers stay home" );
            return false;
        }
        if ( loadRequired( _scheduleDataPath, _pCatalog ) == false )
            return false;
        if ( _pCatalog->getNPCs().empty() )
        {
            SW_LOG_ERROR_ID( "FarmVillageGameMode.ReadButListsNo", "[Village] %# was read but lists no villager - the villagers stay home", _scheduleDataPath.c_str() );
            return false;
        }
        const ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
        {
            for ( const NPCScheduleDef& npc : _pCatalog->getNPCs() )
            {
                if ( pReputation->requireReputation().hasRequiredActivities( npc._id, { BondRules::kTalkActivity, BondRules::kGiftActivity } ) == false )
                    return false; // 선물은 `FarmLifeGameModeComponent` 가 같은 주민에게 한다
            }
        }
        if ( rebuildNavGrid() == false )
            return false;
        const WorldClock& clock = pState->getClock();
        if ( initializeSchedule( clock ) == false )
            return false; // 범위 밖 설정은 일정 시스템이 오류를 남겼다
        if ( _bHasPendingSave )
        {
            // 일정이 서기 전에 읽은 저장(세이브 불러오기)을 지금 건다 — 끼어들기 · 호감도 · 약속 결과가 시계만으로는 나오지 않는다.
            _schedule.restoreSaveState( _pendingSave );
            _pendingSave     = ScheduleSaveState{};
            _bHasPendingSave = false;
        }
        showAllNPCs();
        SW_LOG_INFO_ID( "FarmVillageGameMode.VillagerFollowDay", "[Village] %# villager(s) follow %# from day %# %#:%#", _schedule.getNPCCount(), _scheduleDataPath.c_str(), clock.getDay(), clock.getWholeHour(),
                        clock.getMinute() );
        return true;
    }

    void FarmVillageGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kFarmVillageStateFormat );
        if ( io.isOk() == false )
            return;
        ScheduleSaveState state;
        if ( io.isWriting() )
        {
            if ( _bHasPendingSave )
                state = _pendingSave; // 아직 걸지 않은 저장은 그대로 다시 싣는다(일정이 서기 전의 핫 리로드)
            else
                _schedule.fillSaveState( state );
            // 실을 수 없으면 직렬화기가 아카이브를 오류 상태로 두어 저장 전체가 실패한다(이유는 직렬화기가 알린다).
            if ( BinarySerializer::serialize( &state, *ScheduleSaveState::StaticType(), io.getArchive(), {}, SerializeContext::getDefault( SerializePurpose::SaveGame ) ) == false )
                SW_LOG_ERROR_ID( "FarmVillageGameMode.ScheduleSaveStateCould", "[Village] the schedule save state could not be written" );
            return;
        }
        // 임시에 끝까지 읽은 뒤에만 바꾼다(반쯤 읽은 상태를 남기지 않는다).
        if ( io.validate( BinarySerializer::deserialize( &state, *ScheduleSaveState::StaticType(), io.getArchive(), {}, SerializeContext::getDefault( SerializePurpose::SaveGame ) ).isRead() ) == false )
        {
            SW_LOG_ERROR_ID( "FarmVillageGameMode.ScheduleSaveStateCould2", "[Village] the schedule save state could not be read" );
            return;
        }
        if ( _schedule.getNPCCount() > 0 )
        {
            // 일정표가 다시 읽혔으면 새 판으로 일정을 다시 세운 뒤 저장을 건다(NPC 는 id 로 다시 찾는다). 빈 일정표는 받지 않는다 — 지금 일정이 그대로다.
            const bool bCatalogReloaded = _schedule.getCatalog() != _pCatalog.get();
            if ( bCatalogReloaded )
            {
                const GameStateComponent* const pState          = GameStateComponent::findOnOwner( *this );
                const bool                      bScheduleOpened = _pCatalog->getNPCs().empty() == false && pState != nullptr && initializeSchedule( pState->getClock() );
                if ( io.validate( bScheduleOpened ) == false )
                    return;
            }
            _schedule.restoreSaveState( state );
            if ( bCatalogReloaded )
                showAllNPCs();
            return;
        }
        _pendingSave     = std::move( state );
        _bHasPendingSave = true;
    }

    void FarmVillageGameModeComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr )
            return;
        // 일정의 날씨는 판 상태 날씨의 id 다(farm.weather.xml 의 sunny · rain — 일정 달력 villagers.schedules.xml 의 weathers 와 같은 이름).
        _schedule.setWeather( pState->getWeather().getCurrent() );
        // 호감도의 원본은 플레이어 평판이다 — 일정의 값은 여기서 받는 사본이다(평판이 없으면 불러온 값을 둔다).
        const ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
            pReputation->requireReputation().writeScheduleAffinity( _schedule );
        const WorldClock& clock = pState->getClock();
        _schedule.update( clock );
        // 일정의 걸음(게임 분당 거리)을 실제 초당 거리로 — 시계가 빨라지면(빨리 감기) 몸도 그만큼 빨리 걷는다.
        const float32 minutesPerSecond = static_cast<float32>( constant::time::kMinutesPerDay ) / MathUtil::max( clock.getSettings()._dayLength.toSecondsFloat32(), 1.0f ) * clock.getTimeScale();
        // 정의는 일정이 든 자리 번호로 바로 읽는다. 프레임마다 NPC 마다 id 로 카탈로그를 찾지 않고, 일정이 서 있는 그 카탈로그의 정의만 본다.
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            _listPosition[static_cast<size_t>( npcIndex )]  = _schedule.getNPCView( npcIndex )._location._position;
            _listBodySpeed[static_cast<size_t>( npcIndex )] = _schedule.getNPCDef( npcIndex )._unitsPerMinute * minutesPerSecond * _bodyCatchUpScale;
        }
    }

    optional<int32> FarmVillageGameModeComponent::findNearestVillagerIndex( const float3& position ) const
    {
        optional<int32> nearest;
        float32         nearestDistance = _talkRadius;
        for ( int32 npcIndex = 0; npcIndex < static_cast<int32>( _listPosition.size() ); ++npcIndex )
        {
            const float32 distance = float3::getHorizontalDistance( position, _listPosition[static_cast<size_t>( npcIndex )] );
            if ( distance <= nearestDistance )
            {
                nearest         = npcIndex;
                nearestDistance = distance;
            }
        }
        return nearest;
    }

    optional<hashed_string> FarmVillageGameModeComponent::findVillagerNear( const float3& position ) const
    {
        const optional<int32> nearest = findNearestVillagerIndex( position );
        if ( nearest.has_value() == false )
            return nullopt;
        return _schedule.getNPCID( *nearest );
    }

    void FarmVillageGameModeComponent::onFlush( GameObjectManager& manager, bool bRespawnViews )
    {
        // 모습을 다시 세우는 판은 단계 표를 다시 읽는다. 그 밖의 플러시(소리 등)는 풀린 때만 건다(복원 · 핫 리로드 뒤)
        if ( bRespawnViews )
            _significancePolicy.reset();
        if ( _significancePolicy.isActive() == false )
            registerSignificancePolicy( manager );
        if ( bRespawnViews == false )
            return;
        _nextVillagerIndex = 0;
        if ( isOpening() )
            return; // `continueOpening` 이 하나씩 세운다 — 몸은 일정을 따라가기만 해 늦게 서도 규칙이 같다
        while ( _nextVillagerIndex < _schedule.getNPCCount() )
        {
            spawnNextVillager( manager );
        }
    }

    bool FarmVillageGameModeComponent::continueOpening( GameObjectManager& manager )
    {
        if ( _nextVillagerIndex < _schedule.getNPCCount() )
            spawnNextVillager( manager );
        return _nextVillagerIndex >= _schedule.getNPCCount();
    }

    void FarmVillageGameModeComponent::spawnNextVillager( GameObjectManager& manager )
    {
        const int32 npcIndex = _nextVillagerIndex;
        ++_nextVillagerIndex;
        // 이름은 `Villager.<NPC id>` — 시나리오가 `Object.*` 감시 값의 target 으로 쓴다.
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "Villager.%#", _schedule.getNPCID( npcIndex ).c_str() );
        GameObject* pVillager = spawnPrefab( manager, _villagerPrefab, SpawnedChildKey::make( 0, static_cast<uint32>( npcIndex ) ), name.c_str() ); // 일정의 NPC 칸은 판 안에서 지우지 않는다
        if ( pVillager == nullptr )
            return;
        // 일정 NPC 정체는 이름이 아니라 칸으로 잇는다(디버그 HUD · 상호작용 끼어들기가 읽는다).
        NPCScheduleComponent* pNPC = pVillager->getComponent<NPCScheduleComponent>();
        if ( pNPC == nullptr )
            pNPC = pVillager->addComponent<NPCScheduleComponent>();
        if ( pNPC != nullptr )
            pNPC->setNPCID( _schedule.getNPCID( npcIndex ) );
        FarmVillagerComponent* pView = pVillager->getComponent<FarmVillagerComponent>();
        if ( pView != nullptr )
            pView->assignVillager( getOwner().getHandle(), npcIndex );
        // 외형은 NPC 마다 다르게 — 프리셋을 번호로 돌려 고르고 번호를 씨앗으로 준다(같은 저장이면 같은 사람이 같은 차림이다).
        CharacterAppearanceComponent* pAppearance = pVillager->getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr && _listVillagerPreset.empty() == false )
            pAppearance->setPreset( _listVillagerPreset[static_cast<size_t>( npcIndex ) % _listVillagerPreset.size()].key(), static_cast<uint32>( npcIndex + 1 ) );
    }

    AbsolutePosition FarmVillageGameModeComponent::getVillagerPosition( int32 npcIndex ) const
    {
        const float3* const pPosition = VectorUtil::findAt( _listPosition, npcIndex );
        return AbsolutePosition{ pPosition != nullptr ? *pPosition : float3{} };
    }

    NavAgentSettings FarmVillageGameModeComponent::makeBodySettings( int32 npcIndex ) const
    {
        const float32* const pSpeed = VectorUtil::findAt( _listBodySpeed, npcIndex );
        NavAgentSettings     settings;
        settings._maxSpeed        = pSpeed != nullptr ? *pSpeed : 0.0f;
        settings._maxAcceleration = settings._maxSpeed * _bodyAccelerationPerSpeed;
        settings._slowDistance    = _bodySlowDistance;
        return settings;
    }

    void FarmVillageGameModeComponent::collectNeighborPositions( int32 npcIndex, vector<float3>& outListPosition ) const
    {
        // 자기 앞 구간과 뒤 구간을 범위 복사로 옮긴다(원소마다 push_back 하지 않는다). 범위 밖 번호면 전부 이웃이다.
        const size_t selfIndex = VectorUtil::isValidIndex( _listPosition, npcIndex ) ? static_cast<size_t>( npcIndex ) : _listPosition.size();
        outListPosition.assign( _listPosition.begin(), _listPosition.begin() + static_cast<ptrdiff_t>( selfIndex ) );
        if ( selfIndex < _listPosition.size() )
            outListPosition.insert( outListPosition.end(), _listPosition.begin() + static_cast<ptrdiff_t>( selfIndex + 1 ), _listPosition.end() );
    }
} // namespace sw
