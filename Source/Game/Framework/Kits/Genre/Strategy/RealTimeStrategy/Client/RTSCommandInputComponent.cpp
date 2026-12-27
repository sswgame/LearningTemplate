#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSCommandInputComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 고른 유닛 · 부대를 모든 게임의 상태 스냅샷에 올립니다. */
        const StatefulComponentAutoRegister<RTSCommandInputComponent> s_rTSCommandInputComponentStateRegistration{ "RTSCommandInputComponent" };

        struct RTSCommandInputComponentInternal
        {
            static constexpr int32   kGeyserSearchRadius = 8;     ///< 정제소를 놓을 간헐천을 커서 둘레에서 찾는 반경(칸)
            static constexpr float32 kDragBoxThickness   = 0.05f; ///< 끌기 상자의 두께 · 가장 얇은 폭(m)

            /** @brief `submitCommand` 결과(0 보다 크면 받은 유닛 수, 음수면 서버로 보냄, 0 이면 거절)를 로그 글로 바꿉니다. */
            static const utf8* describeSubmit( int32 count ) { return count > 0 ? "ok" : count < 0 ? "sent"
                                                                                                   : "refused"; }
        };
    } // namespace

    RTSCommandInputComponent::RTSCommandInputComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&RTSCommandInputComponent::updateInput, &RTSCommandInputComponent::submitInput>() )
        , _dragStart{}
        , _dragPoint{}
        , _appliedMatchID{ 0 }
        , _bNamesValid{ SW_FALSE }
        , _bDragging{ SW_FALSE }
        , _bDragPointValid{ SW_FALSE }
        , _bAttackMovePending{ SW_FALSE }
        , _bPatrolPending{ SW_FALSE }
        , _bFormation{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RTSCommandInputComponent::~RTSCommandInputComponent() = default;

    const SkirmishGameModeComponent* RTSCommandInputComponent::findGameMode() const
    {
        return getOwner().getComponent<SkirmishGameModeComponent>();
    }

    optional<int32> RTSCommandInputComponent::countSelectedMoving() const
    {
        const SkirmishGameModeComponent* const pDirector = findGameMode();
        if ( pDirector == nullptr )
            return nullopt;
        int32 count = 0;
        for ( const RTSUnitID unitID : _selection.getSelected() )
        {
            const RTSUnit* const  pUnit  = pDirector->getWorld().findUnit( unitID );
            const RTSOrder* const pOrder = pUnit != nullptr ? pUnit->findOrder() : nullptr;
            if ( pOrder != nullptr && pOrder->_type == RTSOrderKind::Move )
                ++count;
        }
        return count;
    }

    optional<float32> RTSCommandInputComponent::findFormationSpread() const
    {
        const SkirmishGameModeComponent* const pDirector = findGameMode();
        if ( pDirector == nullptr )
            return nullopt;
        vector<float3> listTarget;
        for ( const RTSUnitID unitID : _selection.getSelected() )
        {
            const RTSUnit* const  pUnit  = pDirector->getWorld().findUnit( unitID );
            const RTSOrder* const pOrder = pUnit != nullptr ? pUnit->findOrder() : nullptr;
            if ( pOrder != nullptr )
                listTarget.push_back( pOrder->_target );
        }
        float32 spread = 0.0f;
        for ( const float3& left : listTarget )
        {
            for ( const float3& right : listTarget )
            {
                spread = MathUtil::max( spread, float3::getHorizontalDistance( left, right ) );
            }
        }
        return spread;
    }

    optional<int32> RTSCommandInputComponent::countPrimaryQueue() const
    {
        const SkirmishGameModeComponent* const pDirector = findGameMode();
        const RTSUnit* const                   pPrimary  = pDirector != nullptr ? pDirector->getWorld().findUnit( _selection.getPrimary() ) : nullptr;
        if ( pPrimary == nullptr || pPrimary->isBuilding() == false )
            return nullopt;
        return static_cast<int32>( pPrimary->_listProduction.size() );
    }

    void RTSCommandInputComponent::serializeState( StateIO& io )
    {
        if ( io.isReading() )
            _selection.setMaxCount( _maxSelectionCount ); // 상한을 넘는 고르기(꾸민 바이트)는 읽기가 거절한다
        io.reflected( *this );
    }

    void RTSCommandInputComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        _bDragging          = SW_FALSE;
        _bDragPointValid    = SW_FALSE;
        _bAttackMovePending = SW_FALSE;
    }

    bool RTSCommandInputComponent::tryGetDragBox( float3& outCenter, float3& outScale ) const
    {
        if ( _bDragging == SW_FALSE || _bDragPointValid == SW_FALSE )
            return false;
        constexpr float32 thickness = RTSCommandInputComponentInternal::kDragBoxThickness;
        outCenter                   = float3{ ( _dragStart._x + _dragPoint._x ) * 0.5f, thickness, ( _dragStart._z + _dragPoint._z ) * 0.5f };
        outScale                    = float3{ MathUtil::abs( _dragPoint._x - _dragStart._x ) + thickness, thickness, MathUtil::abs( _dragPoint._z - _dragStart._z ) + thickness };
        return true;
    }

    void RTSCommandInputComponent::updateInput( GameObjectManager& manager, SkirmishGameModeComponent& director )
    {
        const uint64 matchID = director.getMatchID();
        if ( _appliedMatchID != matchID || _selectionMatchID != matchID )
            applyMatch( manager, director );
        playStepEvents( manager, director );
        _selection.prune( director.getWorld() );
        dispatchInput( manager, director );
    }

    void RTSCommandInputComponent::submitInput( const GameModeInput& inputMap, SkirmishGameModeComponent& director )
    {
        if ( _bNamesValid == SW_FALSE )
            return;
        // 카메라 이동과 확대는 리그(PostPhysics)가 읽는다. 여기서는 속도, 일시정지, 명령을 처리한다. 키는 입력 맵이 정한다.
        // 거절은 디렉터가 알린다.
        inputMap.submitSpeedActions( director, _pauseAction, _fasterAction, _slowerAction );
        if ( inputMap.wasActionTriggered( _statusAction ) )
            director.getMatch().logStatus();
        if ( inputMap.wasActionTriggered( _replayAction ) && director.startReplay() == false )
            SW_LOG_INFO_ID( "RTSCommandInput.ReplayRefused", "[Skirmish] this match cannot be replayed (loaded from a save or played over the network)" );
        if ( director.isLocalPlayerHuman() && director.isMatchEnded() == false )
            updateHumanCommands( inputMap.getManager(), director, inputMap );
    }

    void RTSCommandInputComponent::applyMatch( GameObjectManager& manager, const SkirmishGameModeComponent& director )
    {
        // 유닛 id 는 판마다 처음부터 다시 나간다 — 다른 판(세이브 판이 맞지 않아 새로 연 판 포함)의 고르기는 우연히 겹친 유닛을 가리키므로 버린다.
        if ( _selectionMatchID != director.getMatchID() )
            _selection = RTSSelection{};
        _selectionMatchID   = director.getMatchID();
        _appliedMatchID     = director.getMatchID();
        _bDragging          = SW_FALSE;
        _bAttackMovePending = SW_FALSE; // 앞 판에서 A 를 누른 채 끝났어도 새 판의 첫 클릭은 선택이다
        _selection.setPlayer( director.getLocalPlayer() );
        _selection.setMaxCount( _maxSelectionCount );
        _bNamesValid = hasValidNames( director ) ? SW_TRUE : SW_FALSE;

        // 사람 쪽은 글자 키가 명령이라 카메라는 방향키만 쓴다. 둘 다 AI 면 맵 전체가 보이게 물러선 프리셋(`_watchCameraPreset`, 씬 데이터)으로 시작하고 WASD 도 카메라를 움직인다.
        // 프리셋 고르기는 카메라 오브젝트의 시작 순서에 기대지 않는다(`startWithPreset` — 시작 전이면 시작 프리셋, 뒤면 컷).
        const bool                     bHuman = director.isLocalPlayerHuman();
        CameraDirectorComponent* const pRig   = findCameraRig( manager );
        if ( pRig != nullptr )
        {
            pRig->setPanAction( bHuman ? _playerPanAction : _spectatorPanAction ); // 플레이할 때 WASD 는 명령 단축키다.
            if ( bHuman == false )
            {
                pRig->setFocusPoint( manager.getWorldOrigin().toLocal( _watchFocus ) );
                pRig->startWithPreset( _watchCameraPreset.key() );
            }
        }
        // 2 인 대전의 클라이언트(1 번, 북동)는 씬의 카메라 초점(0 번 본진)이 아니라 자기 본진에서 시작한다.
        const RTSPlayer* pLocalPlayer = director.getWorld().findPlayer( director.getLocalPlayer() );
        const bool       bRemoteSeat  = bHuman && director.getLocalPlayer() != 0;
        const bool       bCanFocus    = pRig != nullptr && pLocalPlayer != nullptr;
        if ( bRemoteSeat && bCanFocus )
            pRig->setFocusPoint( manager.getWorldOrigin().toLocal( float3{ pLocalPlayer->_startPosition._x, 0.0f, pLocalPlayer->_startPosition._z } ) );
        if ( bHuman )
        {
            SW_LOG_INFO_ID( "RTSCommandInput.YouBlueDragSelect", "[Skirmish] you are %# - drag to select, right click to move/attack/gather, A attack-move, S stop, H hold, Q/W/E train, Delete cancel the last train, Ctrl+click same type, "
                                                                 "B depot · N barracks · G refinery · Y academy · F factory · T starport · U bunker at the cursor, Ctrl+1..9 groups, arrows pan, "
                                                                 "wheel zoom, - = speed, P pause, F1 status",
                            director.getLocalPlayer() == 0 ? "blue" : "red" );
        }
        else
        {
            SW_LOG_INFO_ID( "RTSCommandInput.WatchingComputerVsComputer", "[Skirmish] watching computer vs computer - arrows/WASD pan, wheel zoom, - = speed, P pause, F1 status" );
        }
    }

    bool RTSCommandInputComponent::hasValidNames( const SkirmishGameModeComponent& director ) const
    {
        static constexpr const utf8* kOwner = "RTSCommandInputComponent";
        bool                         bValid = true;
        if ( _listBuildAction.size() != _listBuildUnitID.size() )
        {
            SW_LOG_ERROR_ID( "RTSCommandInput.BuildActionsButBuild", "%#: %# build actions but %# build units - they pair by index", kOwner, static_cast<uint32>( _listBuildAction.size() ),
                             static_cast<uint32>( _listBuildUnitID.size() ) );
            bValid = false;
        }
        for ( const CatalogKey<RTSUnitDef>& unitID : _listBuildUnitID )
        {
            if ( director.findCatalog()->find( unitID ) != nullptr ) // 열린 판은 카탈로그를 쥐고 있다
                continue;
            SW_LOG_ERROR_ID( "RTSCommandInput.BuildUnitNot", "%#: build unit '%#' is not in the game mode's unit catalog", kOwner, unitID.c_str() );
            bValid = false;
        }
        // 관전 카메라 프리셋은 씬 데이터가 준다(코드에 기본 이름이 없다). 카탈로그에 있는지는 카메라가 시작할 때 본다(`CameraDirectorComponent::startWithPreset`).
        if ( _watchCameraPreset.empty() )
        {
            SW_LOG_ERROR_ID( "RTSCommandInput.WatchCameraPresetEmptySceneMust", "%#: _watchCameraPreset is empty - the scene must name the camera preset for AI vs AI", kOwner );
            bValid = false;
        }
        // 입력 액션은 입력 맵에 있어야 한다. 입력이 없는 실행(헤드리스)은 보지 않는다.
        const InputSubsystem* pInput = game::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return bValid;
        const InputMap& inputMap = pInput->getInputMap();
        bValid                   = inputMap.hasAllActions( { &_selectAction, &_orderAction, &_addToSelectionAction, &_groupModifierAction, &_attackMoveAction, &_holdAction,
                                                             &_stopAction, &_cancelTrainAction, &_jumpToSelectionAction, &_fasterAction, &_slowerAction, &_pauseAction, &_statusAction,
                                                             &_playerPanAction, &_spectatorPanAction, &_patrolAction, &_stanceAction, &_formationAction,
                                                             &_unloadAction, &_gateAction, &_tradeAction, &_replayAction },
                                                           kOwner ) &&
                                   bValid;
        bValid                   = inputMap.hasAllActions( _listGroupAction, static_cast<size_t>( RTSSelection::kGroupCount ), kOwner ) && bValid;
        bValid                   = inputMap.hasAllActions( _listTrainAction, _listTrainAction.size(), kOwner ) && bValid;
        bValid                   = inputMap.hasAllActions( _listBuildAction, _listBuildAction.size(), kOwner ) && bValid;
        return bValid;
    }

    void RTSCommandInputComponent::updateHumanCommands( GameObjectManager& manager, SkirmishGameModeComponent& director, const GameModeInput& inputMap )
    {
        const RTSSimulation& world = director.getWorld();
        float3               point{};
        const bool           bPointValid = tryGetGroundPoint( manager, director, inputMap, point );
        const bool           bShift      = inputMap.isActionDown( _addToSelectionAction );
        const bool           bControl    = inputMap.isActionDown( _groupModifierAction );
        updateDrag( director, inputMap, point, bPointValid );

        // 공격 이동 조준은 다른 명령 · 부대 호출이 취소한다(스타크래프트의 오른쪽 클릭 · 단축키 취소). 남기면 다음 왼쪽 클릭이 선택 대신 공격 이동이 된다.
        if ( inputMap.wasActionTriggered( _orderAction ) )
        {
            _bAttackMovePending = SW_FALSE;
            if ( bPointValid )
                issueOrder( director, point, bShift );
        }

        // 명령 단축키는 선택한 것이 모두 내 것일 때만 동작한다.
        if ( _selection.isCommandable( world ) && _selection.getSelected().empty() == false )
        {
            if ( inputMap.wasActionTriggered( _attackMoveAction ) )
            {
                _bAttackMovePending = SW_TRUE;
                _bPatrolPending     = SW_FALSE;
                SW_LOG_INFO_ID( "RTSCommandInput.AttackMoveLeftClick", "[Skirmish] attack-move - left click a target point" );
            }
            if ( inputMap.wasActionTriggered( _patrolAction ) )
            {
                // 순찰도 같은 왼쪽 클릭 조준을 쓴다 — 취소 규칙을 함께 받는다.
                _bAttackMovePending = SW_TRUE;
                _bPatrolPending     = SW_TRUE;
                SW_LOG_INFO_ID( "RTSCommandInput.PatrolLeftClick", "[Skirmish] patrol - left click the other end" );
            }
            if ( inputMap.wasActionTriggered( _stanceAction ) )
            {
                const RTSUnit* const pPrimary = world.findUnit( _selection.getPrimary() );
                if ( pPrimary != nullptr )
                {
                    RTSCommand command;
                    command._kind      = RTSCommandKind::Stance;
                    command._listUnit  = _selection.getSelected();
                    command._stance    = pPrimary->_stance == RTSStance::Passive ? RTSStance::Aggressive : static_cast<RTSStance>( static_cast<uint8>( pPrimary->_stance ) + 1 );
                    const uint8 stance = static_cast<uint8>( command._stance );
                    (void)director.submitCommand( std::move( command ) );
                    SW_LOG_INFO_ID( "RTSCommandInput.Stance", "[Skirmish] stance %# (0 aggressive, 1 defensive, 2 passive)", stance );
                }
            }
            if ( inputMap.wasActionTriggered( _formationAction ) )
            {
                _bFormation = _bFormation == SW_TRUE ? SW_FALSE : SW_TRUE;
                SW_LOG_INFO_ID( "RTSCommandInput.Formation", "[Skirmish] formation %#", _bFormation == SW_TRUE ? "on" : "off" );
            }
            const bool bUnload = inputMap.wasActionTriggered( _unloadAction );
            if ( bUnload || inputMap.wasActionTriggered( _gateAction ) )
            {
                RTSCommand command;
                command._kind     = bUnload ? RTSCommandKind::Unload : RTSCommandKind::Gate;
                command._listUnit = _selection.getSelected();
                const int32 count = director.submitCommand( std::move( command ) );
                if ( bUnload )
                    SW_LOG_INFO_ID( "RTSCommandInput.Unload", "[Skirmish] unloaded %# units", count );
                else
                    SW_LOG_INFO_ID( "RTSCommandInput.Gate", "[Skirmish] toggled %# gates", count );
            }
            if ( inputMap.wasActionTriggered( _tradeAction ) )
            {
                RTSCommand command;
                command._kind     = RTSCommandKind::Trade;
                command._listUnit = _selection.getSelected();
                if ( director.getWorld().tryGetTradeOffer( director.getLocalPlayer(), command._defID, command._boughtResource ) )
                {
                    const hashed_string sold   = command._defID;
                    const hashed_string bought = command._boughtResource;
                    const int32         count  = director.submitCommand( std::move( command ) );
                    SW_LOG_INFO_ID( "RTSCommandInput.Trade", "[Skirmish] %# markets sold %# for %#", count, sold.c_str(), bought.c_str() );
                }
            }
            const bool bHold = inputMap.wasActionTriggered( _holdAction );
            if ( bHold || inputMap.wasActionTriggered( _stopAction ) )
            {
                _bAttackMovePending = SW_FALSE;
                RTSCommand command;
                command._kind     = bHold ? RTSCommandKind::Hold : RTSCommandKind::Stop;
                command._listUnit = _selection.getSelected();
                (void)director.submitCommand( std::move( command ) ); // 받은 수는 쓰지 않는다
            }
            for ( size_t productIndex = 0; productIndex < _listTrainAction.size(); ++productIndex )
            {
                if ( inputMap.wasActionTriggered( _listTrainAction[productIndex] ) )
                    trainFromPrimary( director, static_cast<int32>( productIndex ) );
            }
            if ( inputMap.wasActionTriggered( _cancelTrainAction ) )
                cancelTrainFromPrimary( director );
            // 건설 단축키 표는 씬 데이터다(액션 · 지을 유닛 id 가 같은 자리). 길이가 같은지는 판이 열릴 때 봤다.
            for ( size_t buildIndex = 0; bPointValid && buildIndex < _listBuildAction.size(); ++buildIndex )
            {
                if ( inputMap.wasActionTriggered( _listBuildAction[buildIndex] ) )
                    orderBuild( director, _listBuildUnitID[buildIndex].key(), point );
            }
        }

        // 부대 입력: Ctrl + 숫자는 지정, Shift + 숫자는 추가, 숫자는 호출이다. 부대 액션 수는 판이 열릴 때 `RTSSelection::kGroupCount` 와 맞는지 봤다.
        for ( int32 group = 0; group < static_cast<int32>( _listGroupAction.size() ); ++group )
        {
            if ( inputMap.wasActionTriggered( _listGroupAction[static_cast<size_t>( group )] ) == false )
                continue;
            _bAttackMovePending = SW_FALSE;
            if ( bControl )
                _selection.assignGroup( group );
            else if ( bShift )
                _selection.addToGroup( group );
            else if ( _selection.recallGroup( world, group ) )
                SW_LOG_INFO_ID( "RTSCommandInput.GroupUnits", "[Skirmish] group %# - %# units", group, static_cast<int32>( _selection.getSelected().size() ) );
        }
        if ( inputMap.wasActionTriggered( _jumpToSelectionAction ) )
        {
            // 선택한 유닛으로 이동한다. 카메라 디렉터는 다음 프레임의 PostPhysics 틱 뒤에 이 초점을 읽는다.
            const RTSUnit* const           pPrimary = world.findUnit( _selection.getPrimary() );
            CameraDirectorComponent* const pRig     = findCameraRig( manager );
            if ( pPrimary != nullptr && pRig != nullptr )
                pRig->setFocusPoint( manager.getWorldOrigin().toLocal( float3{ pPrimary->_position._x, 0.0f, pPrimary->_position._z } ) );
        }
    }

    void RTSCommandInputComponent::updateDrag( SkirmishGameModeComponent& director, const GameModeInput& inputMap, const float3& point, bool bPointValid )
    {
        const RTSSimulation& world        = director.getWorld();
        const hashed_string& selectAction = _selectAction;
        const bool           bShift       = inputMap.isActionDown( _addToSelectionAction );
        if ( bPointValid && inputMap.wasActionPressed( selectAction ) )
        {
            if ( _bAttackMovePending == SW_TRUE )
            {
                // A 다음 선택(왼쪽 클릭)이면 선택한 병력을 그 위치로 공격 이동시킨다.
                _bAttackMovePending = SW_FALSE;
                // 초무기 건물을 골랐으면 같은 조준이 발사다(레드얼렛의 초무기 커서).
                const RTSUnit* const pAiming = world.findUnit( _selection.getPrimary() );
                const bool           bLaunch = pAiming != nullptr && pAiming->_pDef->isSuperweapon();
                RTSCommand           command;
                const bool           bPatrol = _bPatrolPending == SW_TRUE;
                command._kind                = bLaunch ? RTSCommandKind::Launch : ( bPatrol ? RTSCommandKind::Patrol : RTSCommandKind::GroupMove );
                command._listUnit            = _selection.getSelected();
                command._target              = point;
                command._bAttackMove         = SW_TRUE;
                command._bFormation          = _bFormation;
                command._bQueue              = bShift ? SW_TRUE : SW_FALSE;
                const int32 count            = director.submitCommand( std::move( command ) );
                if ( bLaunch )
                    SW_LOG_INFO_ID( "RTSCommandInput.Launch", "[Skirmish] launch at (%#, %#): %#", static_cast<int32>( point._x ), static_cast<int32>( point._z ), RTSCommandInputComponentInternal::describeSubmit( count ) );
                else if ( bPatrol )
                    SW_LOG_INFO_ID( "RTSCommandInput.UnitsPatrol", "[Skirmish] %# units patrol to (%#, %#)", count, static_cast<int32>( point._x ), static_cast<int32>( point._z ) );
                else
                    SW_LOG_INFO_ID( "RTSCommandInput.UnitsAttackMove", "[Skirmish] %# units attack-move to (%#, %#)", count, static_cast<int32>( point._x ), static_cast<int32>( point._z ) );
                return;
            }
            _bDragging = SW_TRUE;
            _dragStart = point;
        }
        _bDragPointValid = bPointValid ? SW_TRUE : SW_FALSE;
        if ( bPointValid )
            _dragPoint = point;
        if ( _bDragging == SW_FALSE || inputMap.isActionDown( selectAction ) )
            return;

        // 버튼을 놓았다. 짧게 끌었으면 클릭(그 위치의 유닛 하나)이고, 길게 끌었으면 사각형 선택이다.
        _bDragging            = SW_FALSE;
        const float3  end     = bPointValid ? point : _dragStart;
        const float32 dragged = MathUtil::max( MathUtil::abs( end._x - _dragStart._x ), MathUtil::abs( end._z - _dragStart._z ) );
        if ( dragged < _clickDragThreshold )
        {
            const RTSUnitID pickedID  = world.pickUnit( end );
            const bool      bSameType = pickedID.isValid() && inputMap.isActionDown( _groupModifierAction ); // Ctrl + 클릭: 근처의 같은 종류를 모두 고른다
            if ( bSameType )
            {
                const float3 cornerA{ end._x - _sameTypeRange, 0.0f, end._z - _sameTypeRange };
                const float3 cornerB{ end._x + _sameTypeRange, 0.0f, end._z + _sameTypeRange };
                _selection.selectSameType( world, pickedID, cornerA, cornerB );
            }
            else if ( pickedID.isValid() )
            {
                _selection.selectUnit( world, pickedID, bShift ? SelectionMode::Toggle : SelectionMode::Replace );
            }
            else if ( bShift == false )
            {
                _selection.clear();
            }
        }
        else
        {
            _selection.selectInRect( world, _dragStart, end, bShift ? SelectionMode::Add : SelectionMode::Replace );
        }
        const RTSUnit* pPrimary = world.findUnit( _selection.getPrimary() );
        if ( pPrimary != nullptr )
        {
            SW_LOG_INFO_ID( "RTSCommandInput.SelectedUnits", "[Skirmish] selected %# (%# units)", pPrimary->_pDef->_name.c_str(), static_cast<int32>( _selection.getSelected().size() ) );
            (void)GameSound::postEvent( _selectSound ); // 소리가 없는 구성이면 내지 않는다
        }
    }

    void RTSCommandInputComponent::issueOrder( SkirmishGameModeComponent& director, const float3& point, bool bQueue )
    {
        const RTSSimulation& world = director.getWorld();
        if ( _selection.getSelected().empty() || _selection.isCommandable( world ) == false )
            return;
        // 유닛이나 자원을 눌렀으면 하나씩 상황에 맞는 명령(공격, 채취, 이어 짓기)을 낸다. 빈 땅이면 움직이는 것은 무리 이동, 건물은 집결지 지정이다.
        const RTSUnitID targetID = world.pickUnit( point );
        RTSCommand      rally;
        RTSCommand      smart;
        RTSCommand      groupMove;
        rally._kind     = RTSCommandKind::Rally;
        smart._kind     = RTSCommandKind::Smart;
        groupMove._kind = RTSCommandKind::GroupMove;
        for ( RTSCommand* pCommand : { &rally, &smart, &groupMove } )
        {
            pCommand->_target     = point;
            pCommand->_bFormation = _bFormation;
            pCommand->_targetID   = targetID;
            pCommand->_bQueue     = bQueue ? SW_TRUE : SW_FALSE;
        }
        for ( const RTSUnitID unitID : _selection.getSelected() )
        {
            const RTSUnit* pUnit = world.findUnit( unitID );
            if ( pUnit == nullptr )
                continue;
            if ( pUnit->isBuilding() )
                rally._listUnit.push_back( unitID );
            else if ( targetID.isValid() && targetID != unitID )
                smart._listUnit.push_back( unitID );
            else
                groupMove._listUnit.push_back( unitID );
        }
        for ( RTSCommand* pCommand : { &rally, &smart, &groupMove } )
        {
            if ( pCommand->_listUnit.empty() == false )
                (void)director.submitCommand( std::move( *pCommand ) ); // 받은 수는 쓰지 않는다
        }
    }

    void RTSCommandInputComponent::orderBuild( SkirmishGameModeComponent& director, const hashed_string& buildingID, const float3& point )
    {
        const RTSSimulation&    world = director.getWorld();
        const RTSUnitDef* const pDef  = director.findCatalog()->find( buildingID );
        if ( pDef == nullptr )
            return;
        // 선택한 것 중 첫 일꾼이 짓는다. 정제소는 커서에 가까운 빈 간헐천에, 다른 건물은 커서가 중심이 되는 위치에 짓는다.
        RTSUnitID workerID{};
        for ( const RTSUnitID unitID : _selection.getSelected() )
        {
            const RTSUnit* pUnit        = world.findUnit( unitID );
            const bool     bFirstWorker = workerID.isValid() == false && pUnit != nullptr && pUnit->_pDef->_bWorker != SW_FALSE;
            if ( bFirstWorker )
                workerID = unitID;
        }
        if ( workerID.isValid() == false )
        {
            SW_LOG_INFO_ID( "RTSCommandInput.SelectWorkerBuild", "[Skirmish] select a worker to build %#", pDef->_name.c_str() );
            return;
        }
        int2 cell{ GridTopology::floorToCoordinate( point._x ) - pDef->_footprint / 2, GridTopology::floorToCoordinate( point._z ) - pDef->_footprint / 2 };
        if ( pDef->_bExtractor != SW_FALSE && world.tryGetBuildSite( pDef->_id, point, 0, RTSCommandInputComponentInternal::kGeyserSearchRadius, cell ) == false )
        {
            SW_LOG_INFO_ID( "RTSCommandInput.NoFreeGeyserNear", "[Skirmish] no free geyser near the cursor for %#", pDef->_name.c_str() );
            return;
        }
        RTSCommand command;
        command._kind     = RTSCommandKind::Build;
        command._listUnit = { workerID };
        command._defID    = pDef->_id;
        command._cell     = cell;
        const int32 count = director.submitCommand( std::move( command ) );
        SW_LOG_INFO_ID( "RTSCommandInput.Build", "[Skirmish] build %# at (%#, %#): %#", pDef->_name.c_str(), cell._x, cell._y, RTSCommandInputComponentInternal::describeSubmit( count ) );
    }

    void RTSCommandInputComponent::trainFromPrimary( SkirmishGameModeComponent& director, int32 productIndex )
    {
        const RTSUnit* const pPrimary = director.getWorld().findUnit( _selection.getPrimary() );
        if ( pPrimary == nullptr || pPrimary->isBuilding() == false )
            return;
        vector<const RTSUnitDef*> listProduct;
        director.findCatalog()->findProducts( pPrimary->_pDef->_id, listProduct );
        if ( productIndex >= static_cast<int32>( listProduct.size() ) )
            return;
        const RTSUnitDef& product = *listProduct[static_cast<size_t>( productIndex )];
        RTSCommand        command;
        command._kind     = RTSCommandKind::Train;
        command._listUnit = { pPrimary->_id };
        command._defID    = product._id;
        const int32 count = director.submitCommand( std::move( command ) );
        SW_LOG_INFO_ID( "RTSCommandInput.Train", "[Skirmish] train %# at %#: %#", product._name.c_str(), pPrimary->_pDef->_name.c_str(), RTSCommandInputComponentInternal::describeSubmit( count ) );
    }

    void RTSCommandInputComponent::cancelTrainFromPrimary( SkirmishGameModeComponent& director )
    {
        const RTSUnit* const pPrimary = director.getWorld().findUnit( _selection.getPrimary() );
        if ( pPrimary == nullptr || pPrimary->isBuilding() == false )
            return;
        RTSCommand command;
        command._kind     = RTSCommandKind::CancelTrain;
        command._listUnit = { pPrimary->_id };
        const int32 count = director.submitCommand( std::move( command ) );
        SW_LOG_INFO_ID( "RTSCommandInput.CancelTrain", "[Skirmish] cancel the last training at %#: %#", pPrimary->_pDef->_name.c_str(), RTSCommandInputComponentInternal::describeSubmit( count ) );
    }

    bool RTSCommandInputComponent::tryGetGroundPoint( GameObjectManager& manager, const SkirmishGameModeComponent& director, const GameModeInput& inputMap, float3& outPoint ) const
    {
        // 카메라 디렉터가 이 프레임의 PostPhysics 틱 뒤에 낸 포즈로 포인터 아래 땅을 찾는다.
        const CameraDirectorComponent* const pRig = findCameraRig( manager );
        if ( inputMap.tryGetCursorPoint( pRig, outPoint ) == false ) // RTS 월드는 절대 자리다
            return false;
        const NavGrid& grid = director.getWorld().getGrid();
        return 0.0f <= outPoint._x && outPoint._x < static_cast<float32>( grid.getWidth() ) && 0.0f <= outPoint._z && outPoint._z < static_cast<float32>( grid.getHeight() );
    }

    CameraDirectorComponent* RTSCommandInputComponent::findCameraRig( GameObjectManager& manager ) const
    {
        GameObject* const pRigObject = manager.resolveGameObject( _cameraRig );
        return pRigObject != nullptr ? pRigObject->getComponent<CameraDirectorComponent>() : nullptr;
    }

    void RTSCommandInputComponent::playStepEvents( const GameObjectManager& manager, const SkirmishGameModeComponent& director ) const
    {
        // 유닛이 부서지면 누구 것이든 그 위치에서 쇳소리를 낸다. 한 프레임에 여럿이어도 한 번만 낸다(구경하는 AI 대 AI 판에서도 들린다). 동시 재생 상한은 이벤트 데이터가 정한다.
        for ( const RTSEvent& event : director.getStepEvents() )
        {
            if ( event._kind == RTSEvent::Kind::UnitDied )
            {
                (void)GameSound::postEvent( _unitDiedSound, manager.getWorldOrigin().toLocal( event._position ) ); // 소리가 없는 구성이면 내지 않는다
                break;
            }
        }
        if ( director.isLocalPlayerHuman() == false )
            return;
        // 이 화면의 사람에게 알릴 것만 다룬다. 나머지는 판이 로그로 남긴다.
        for ( const RTSEvent& event : director.getStepEvents() )
        {
            const RTSUnitDef* pDef  = director.findCatalog()->find( event._defID );
            const utf8*       pName = pDef != nullptr ? pDef->_name.c_str() : "?";
            // 초무기는 전장의 모두에게 알린다(적의 것도).
            const bool bSuperweaponEvent = event._kind == RTSEvent::Kind::SuperweaponReady || event._kind == RTSEvent::Kind::SuperweaponLaunched;
            const bool bSuperweaponBuilt = event._kind == RTSEvent::Kind::ConstructionComplete && pDef != nullptr && pDef->isSuperweapon();
            if ( bSuperweaponEvent || bSuperweaponBuilt )
            {
                const utf8* pState = event._kind == RTSEvent::Kind::SuperweaponReady ? "ready" : ( event._kind == RTSEvent::Kind::SuperweaponLaunched ? "launched" : "built" );
                SW_LOG_INFO_ID( "RTSCommandInput.Superweapon", "[Skirmish] %# %# by player %# (charge %#s)", pName, pState, event._player.value_or( RTSSimulation::kNoOwner ),
                                static_cast<int32>( pDef != nullptr ? pDef->_chargeTime.toSecondsFloat32() : 0.0f ) );
                (void)GameSound::postEvent( _blockedSound ); // 경보. 소리가 없는 구성이면 내지 않는다
            }
            if ( event._player != director.getLocalPlayer() )
                continue;
            switch ( event._kind )
            {
                case RTSEvent::Kind::ConstructionComplete:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.Complete", "[Skirmish] %# complete", pName );
                    (void)GameSound::postEvent( _builtSound ); // 소리가 없는 구성이면 내지 않는다
                    break;
                }
                case RTSEvent::Kind::ProductionComplete:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.Ready", "[Skirmish] %# ready", pName );
                    break;
                }
                case RTSEvent::Kind::SupplyBlocked:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.NotEnoughSupplyBuild", "[Skirmish] not enough supply - build a Supply Depot (B)" );
                    (void)GameSound::postEvent( _blockedSound ); // 소리가 없는 구성이면 내지 않는다
                    break;
                }
                case RTSEvent::Kind::UnderAttack:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.WeUnderAttack", "[Skirmish] we are under attack at (%#, %#)", static_cast<int32>( event._position._x ), static_cast<int32>( event._position._z ) );
                    break;
                }
                case RTSEvent::Kind::ResearchComplete:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.ResearchComplete", "[Skirmish] research %# complete (age %#)", pName, event._value );
                    (void)GameSound::postEvent( _builtSound ); // 소리가 없는 구성이면 내지 않는다
                    break;
                }
                case RTSEvent::Kind::Promoted:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.Promoted", "[Skirmish] %# promoted to rank %#", pName, event._value );
                    break;
                }
                case RTSEvent::Kind::Captured:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.Captured", "[Skirmish] our %# was captured", pName );
                    (void)GameSound::postEvent( _blockedSound );
                    break;
                }
                case RTSEvent::Kind::Infiltrated:
                {
                    SW_LOG_INFO_ID( "RTSCommandInput.Infiltrated", "[Skirmish] a spy got into our %# (stole %# minerals)", pName, event._value );
                    (void)GameSound::postEvent( _blockedSound );
                    break;
                }
                case RTSEvent::Kind::SuperweaponReady:
                case RTSEvent::Kind::SuperweaponLaunched:
                case RTSEvent::Kind::UnitCreated:
                case RTSEvent::Kind::UnitDied:
                case RTSEvent::Kind::ResourceDepleted:
                case RTSEvent::Kind::ResourcesDeposited:
                case RTSEvent::Kind::PlayerDefeated:
                {
                    break;
                }
            }
        }
    }

    namespace
    {
        struct RTSSelectionInternal
        {
            /** @brief 유닛이 사각형과 겹치는지 반환합니다. 유닛은 몸 기준이고 건물은 중심 기준입니다. */
            static bool isInRect( const RTSUnit& unit, const float3& minCorner, const float3& maxCorner )
            {
                const float32 radius = unit.isMobile() ? unit._pDef->_radius : 0.0f;
                return unit._position._x + radius >= minCorner._x && unit._position._x - radius <= maxCorner._x && unit._position._z + radius >= minCorner._z &&
                       unit._position._z - radius <= maxCorner._z;
            }

            /** @brief 유닛 id 목록을 명령과 같은 꼴(`RTSCommand::serializeState`)로 싣고, 읽을 때 겹친 id 를 거절합니다. */
            static void serializeList( StateIO& io, vector<RTSUnitID>& listUnit )
            {
                vector<RTSUnitID> listRead = listUnit; // 읽다 거절하면 원래 목록을 지킨다
                io.list( listRead, sizeof( uint64 ), [&io]( RTSUnitID& unitID )
                { io.value( unitID ); } );
                if ( io.isWriting() || io.isOk() == false )
                    return;
                // 선택과 부대는 유닛마다 한 번이다(`addUnit`). 꾸민 바이트의 긴 목록이 제곱 시간을 쓰지 않게 정렬해 본다.
                vector<RTSUnitID> listSorted = listRead;
                VectorUtil::sort( listSorted );
                if ( io.validate( std::adjacent_find( listSorted.begin(), listSorted.end() ) == listSorted.end() ) )
                    listUnit = std::move( listRead );
            }

            static void sortCorners( const float3& cornerA, const float3& cornerB, float3& outMin, float3& outMax )
            {
                outMin = float3{ MathUtil::min( cornerA._x, cornerB._x ), 0.0f, MathUtil::min( cornerA._z, cornerB._z ) };
                outMax = float3{ MathUtil::max( cornerA._x, cornerB._x ), 0.0f, MathUtil::max( cornerA._z, cornerB._z ) };
            }
        };
    } // namespace

    void RTSSelection::serializeState( StateIO& io )
    {
        RTSSelectionInternal::serializeList( io, _listSelected );
        io.validate( _maxCount <= 0 || static_cast<int32>( _listSelected.size() ) <= _maxCount );
        for ( vector<RTSUnitID>& listGroup : _arrGroup )
        {
            RTSSelectionInternal::serializeList( io, listGroup );
        }
    }

    RTSSelection::RTSSelection()
        : _listSelected{}
        , _arrGroup{}
        , _player{ 0 }
        , _maxCount{ 0 }
    {
    }

    void RTSSelection::addUnit( RTSUnitID unitID )
    {
        const bool bFull = _maxCount > 0 && static_cast<int32>( _listSelected.size() ) >= _maxCount;
        if ( isSelected( unitID ) || bFull )
            return;
        _listSelected.push_back( unitID );
    }

    void RTSSelection::selectInRect( const RTSSimulation& world, const float3& cornerA, const float3& cornerB, SelectionMode mode )
    {
        float3 minCorner{};
        float3 maxCorner{};
        RTSSelectionInternal::sortCorners( cornerA, cornerB, minCorner, maxCorner );
        vector<RTSUnitID> listMobile;
        RTSUnitID         ownBuilding{};
        RTSUnitID         otherUnit{};
        world.forEachUnit( [&]( const RTSUnit& unit )
        {
            if ( unit.isContained() || RTSSelectionInternal::isInRect( unit, minCorner, maxCorner ) == false )
                return;
            const bool bFirstVisibleOtherUnit = unit._owner != _player && otherUnit.isValid() == false && world.isVisibleTo( _player, unit );
            if ( unit._owner == _player && unit.isMobile() )
                listMobile.push_back( unit._id );
            else if ( unit._owner == _player && ownBuilding.isValid() == false )
                ownBuilding = unit._id;
            else if ( bFirstVisibleOtherUnit )
                otherUnit = unit._id;
        } );
        // 추가 선택은 내 움직이는 유닛끼리만 한다. 건물과 남의 유닛은 혼자만 고른다.
        const bool bExtendSelection = mode != SelectionMode::Replace && listMobile.empty() == false && isCommandable( world );
        if ( bExtendSelection )
        {
            const RTSUnit* pPrimary = world.findUnit( getPrimary() );
            if ( pPrimary == nullptr || pPrimary->isMobile() )
            {
                for ( const RTSUnitID unitID : listMobile )
                {
                    addUnit( unitID );
                }
                return;
            }
        }
        const bool bEmptyDrag = listMobile.empty() && ownBuilding.isValid() == false && otherUnit.isValid() == false;
        if ( bEmptyDrag )
            return; // 빈 땅을 끌면 선택을 그대로 둔다
        _listSelected.clear();
        if ( listMobile.empty() == false )
        {
            for ( const RTSUnitID unitID : listMobile )
            {
                addUnit( unitID );
            }
        }
        else
        {
            _listSelected.push_back( ownBuilding.isValid() ? ownBuilding : otherUnit );
        }
    }

    void RTSSelection::selectUnit( const RTSSimulation& world, RTSUnitID unitID, SelectionMode mode )
    {
        const RTSUnit* pUnit = world.findUnit( unitID );
        if ( pUnit == nullptr )
            return;
        const bool bMerge = mode != SelectionMode::Replace && pUnit->_owner == _player && pUnit->isMobile() && isCommandable( world );
        if ( bMerge )
        {
            const bool bRemoving = mode == SelectionMode::Remove || mode == SelectionMode::Toggle;
            const bool bRemoved  = bRemoving && VectorUtil::removeSingle( _listSelected, unitID ) != 0;
            if ( bRemoved == false && mode != SelectionMode::Remove )
                addUnit( unitID );
            return;
        }
        _listSelected.clear();
        _listSelected.push_back( unitID );
    }

    void RTSSelection::selectSameType( const RTSSimulation& world, RTSUnitID unitID, const float3& cornerA, const float3& cornerB )
    {
        const RTSUnit* pUnit = world.findUnit( unitID );
        if ( pUnit == nullptr )
            return;
        if ( pUnit->_owner != _player )
        {
            selectUnit( world, unitID, SelectionMode::Replace );
            return;
        }
        float3 minCorner{};
        float3 maxCorner{};
        RTSSelectionInternal::sortCorners( cornerA, cornerB, minCorner, maxCorner );
        const hashed_string defID = pUnit->_pDef->_id;
        _listSelected.clear();
        addUnit( unitID );
        world.forEachUnit( [&]( const RTSUnit& unit )
        {
            const bool bSameDefInRect = unit._owner == _player && unit.isContained() == false && unit._pDef->_id == defID && RTSSelectionInternal::isInRect( unit, minCorner, maxCorner );
            if ( bSameDefInRect )
                addUnit( unit._id );
        } );
    }

    void RTSSelection::assignGroup( int32 group )
    {
        if ( group < 0 || group >= kGroupCount )
            return;
        _arrGroup[group] = _listSelected;
    }

    void RTSSelection::addToGroup( int32 group )
    {
        if ( group < 0 || group >= kGroupCount )
            return;
        vector<RTSUnitID>& listGroup = _arrGroup[group];
        for ( const RTSUnitID unitID : _listSelected )
        {
            VectorUtil::addUnique( listGroup, unitID );
        }
    }

    bool RTSSelection::recallGroup( const RTSSimulation& world, int32 group )
    {
        if ( group < 0 || group >= kGroupCount )
            return false;
        prune( world );
        if ( _arrGroup[group].empty() )
            return false;
        _listSelected = _arrGroup[group];
        return true;
    }

    void RTSSelection::prune( const RTSSimulation& world )
    {
        const auto isDead = [&world]( RTSUnitID unitID )
        { return world.findUnit( unitID ) == nullptr; };
        // 탄 유닛은 선택에서 빠지고 부대에는 남는다(내리면 다시 부른다).
        const auto isHidden = [&world]( RTSUnitID unitID )
        {
            const RTSUnit* pUnit = world.findUnit( unitID );
            return pUnit == nullptr || pUnit->isContained();
        };
        VectorUtil::removeIf( _listSelected, isHidden );
        for ( vector<RTSUnitID>& listGroup : _arrGroup )
        {
            VectorUtil::removeIf( listGroup, isDead );
        }
    }

    const vector<RTSUnitID>& RTSSelection::getGroup( int32 group ) const
    {
        static const vector<RTSUnitID> kListEmptyGroup{};
        return 0 <= group && group < kGroupCount ? _arrGroup[group] : kListEmptyGroup;
    }

    bool RTSSelection::isSelected( RTSUnitID unitID ) const
    {
        return VectorUtil::contains( _listSelected, unitID );
    }

    bool RTSSelection::isCommandable( const RTSSimulation& world ) const
    {
        for ( const RTSUnitID unitID : _listSelected )
        {
            const RTSUnit* pUnit = world.findUnit( unitID );
            if ( pUnit != nullptr && pUnit->_owner != _player )
                return false;
        }
        return _listSelected.empty() == false;
    }
} // namespace sw
