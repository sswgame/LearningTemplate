#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityBuildInputComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/ICityAutoPlanner.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 고른 도구를 모든 게임의 상태 스냅샷에 올립니다. */
        const StatefulComponentAutoRegister<CityBuildInputComponent> s_cityBuildInputComponentStateRegistration{ "CityBuildInputComponent" };
    } // namespace

    CityBuildInputComponent::CityBuildInputComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CityBuildInputComponent::updateInput, &CityBuildInputComponent::submitInput>() )
        , _cursorTile{}
        , _cursorSize{ 1 }
        , _bActionsValid{ SW_FALSE }
        , _bCursorValid{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    CityBuildInputComponent::~CityBuildInputComponent() = default;

    void CityBuildInputComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        // 입력 액션은 입력 맵에 있어야 한다. 입력이 없는 실행(헤드리스)은 보지 않는다.
        const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        const bool                  bValid = pInput != nullptr && pInput->getInputMap().hasAllActions( { &_placeAction, &_demolishAction, &_nextToolAction, &_previousToolAction, &_roadToolAction, &_autoPlanAction,
                                                                                                         &_pauseAction, &_fasterAction, &_slowerAction, &_statusAction, &_tradeAction, &_disasterAction },
                                                                                                       "CityBuildInputComponent" );
        _bActionsValid                     = bValid ? SW_TRUE : SW_FALSE;
    }

    void CityBuildInputComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    bool CityBuildInputComponent::tryGetCursor( int2& outTile, int32& outSize ) const
    {
        if ( _bCursorValid == SW_FALSE )
            return false;
        outTile = _cursorTile;
        outSize = _cursorSize;
        return true;
    }

    optional<int32> CityBuildInputComponent::findCursorCellX() const
    {
        if ( _bCursorValid == SW_FALSE )
            return nullopt;
        return _cursorTile._x;
    }

    optional<int32> CityBuildInputComponent::findCursorCellZ() const
    {
        if ( _bCursorValid == SW_FALSE )
            return nullopt;
        return _cursorTile._y;
    }

    void CityBuildInputComponent::updateInput( GameObjectManager& manager, CityBuilderGameModeComponent& director )
    {
        playStepEvents( director );
        dispatchInput( manager, director );
    }

    void CityBuildInputComponent::submitInput( const GameModeInput& inputMap, CityBuilderGameModeComponent& director )
    {
        if ( _bActionsValid == SW_FALSE )
            return;
        // 카메라 이동과 확대는 리그가 읽는다. 키는 입력 맵이 정한다.
        updateTool( director, inputMap );
        // 받지 않는 디렉터가 있다(거절은 디렉터가 정한다).
        inputMap.submitSpeedActions( director, _pauseAction, _fasterAction, _slowerAction );
        if ( inputMap.wasActionTriggered( _autoPlanAction ) )
        {
            ICityAutoPlanner* pAutoPlan = director.getOwner().findInterface<ICityAutoPlanner>();
            if ( pAutoPlan != nullptr ) // 자동 계획이 없는 디렉터는 포트를 내보내지 않는다
                (void)pAutoPlan->submitAutoPlanToggle();
        }
        if ( inputMap.wasActionTriggered( _statusAction ) )
            director.logStatus();
        if ( inputMap.wasActionTriggered( _tradeAction ) && director.submitTradeStep() )
            SW_LOG_INFO_ID( "City.TradeChanged", "[City] 이웃 거래 %# 건이 열려 있습니다", director.findOpenTradeCount().value_or( 0 ) );

        if ( inputMap.wasActionTriggered( _disasterAction ) && director.submitDisaster() )
            (void)GameSound::postEvent( _blockedSound );

        updateCursor( inputMap.getManager(), director, inputMap );
        if ( _bCursorValid == SW_FALSE )
            return;
        // 커서 타일은 포인터 위치로 정하고, 누르는 것은 액션이 정한다. 도로 도구는 누르는 동안 끌어서 잇는다.
        const bool bRoadTool = findSelectedBuilding( director ) == nullptr;
        const bool bRoadDrag = bRoadTool && inputMap.isActionDown( _placeAction ); // 구역도 끌어서 칠한다
        if ( inputMap.wasActionPressed( _placeAction ) || bRoadDrag )
            placeSelected( director );
        if ( inputMap.wasActionTriggered( _demolishAction ) && director.submitDemolish( _cursorTile ) )
            SW_LOG_INFO_ID( "City.Demolished", "[City] demolished (%#, %#)", _cursorTile._x, _cursorTile._y );
    }

    void CityBuildInputComponent::playStepEvents( const CityBuilderGameModeComponent& director ) const
    {
        for ( const CityEvent& event : director.getStepEvents() )
        {
            if ( event._type != CityEvent::Type::HouseEvolved )
                continue;
            (void)GameSound::postEvent( _evolvedSound );
            return; // 한 걸음에 여럿이 올라도 소리는 한 번
        }
    }

    void CityBuildInputComponent::updateTool( const CityBuilderGameModeComponent& director, const GameModeInput& inputMap )
    {
        const CityCatalog& catalog   = *director.findCatalog();                                                             // 열린 판은 카탈로그를 쥐고 있다
        const int32        toolCount = static_cast<int32>( catalog.getBuildings().size() + catalog.getZones().size() ) + 1; // 0 은 도로다
        if ( _selectedTool < 0 || _selectedTool >= toolCount )
            _selectedTool = 0;
        const bool bNextTool     = inputMap.wasActionTriggered( _nextToolAction );
        const bool bPreviousTool = inputMap.wasActionTriggered( _previousToolAction );
        const bool bRoadTool     = inputMap.wasActionTriggered( _roadToolAction );
        if ( bNextTool )
            _selectedTool = ( _selectedTool + 1 ) % toolCount;
        if ( bPreviousTool )
            _selectedTool = ( _selectedTool + toolCount - 1 ) % toolCount;
        if ( bRoadTool )
            _selectedTool = 0;
        const bool bToolChanged = bNextTool || bPreviousTool || bRoadTool;
        if ( bToolChanged == false )
            return;
        const CityBuildingDef* const pDef  = findSelectedBuilding( director );
        const CityZoneDef* const     pZone = findSelectedZone( director );
        if ( pDef != nullptr )
            SW_LOG_INFO_ID( "City.ToolSelected", "[City] tool: %# ($%#)", pDef->_name.c_str(), pDef->_cost );
        else if ( pZone != nullptr )
            SW_LOG_INFO_ID( "City.ZoneToolSelected", "[City] tool: zone %# ($%#)", pZone->_name.c_str(), pZone->_cost );
        else
            SW_LOG_INFO_ID( "City.RoadToolSelected", "[City] tool: Road ($%#)", director.findCatalog()->getRoadCost() );
        (void)GameSound::postEvent( _selectSound );
    }

    void CityBuildInputComponent::updateCursor( const GameObjectManager& manager, const CityBuilderGameModeComponent& director, const GameModeInput& inputMap )
    {
        _bCursorValid                                = SW_FALSE;
        const GameObject* const              pObject = manager.resolveGameObject( _cameraRig );
        const CameraDirectorComponent* const pRig    = pObject != nullptr ? pObject->getComponent<CameraDirectorComponent>() : nullptr;
        float3                               point{};
        if ( inputMap.tryGetCursorPoint( pRig, point ) == false ) // 도시는 절대 자리다
            return;
        _cursorTile   = int2{ GridTopology::floorToCoordinate( point._x ), GridTopology::floorToCoordinate( point._z ) };
        _bCursorValid = director.getCity().findTile( _cursorTile._x, _cursorTile._y ) != nullptr ? SW_TRUE : SW_FALSE;

        const CityBuildingDef* const pDef = findSelectedBuilding( director );
        _cursorSize                       = pDef != nullptr ? pDef->_size : 1;
    }

    void CityBuildInputComponent::placeSelected( CityBuilderGameModeComponent& director )
    {
        const CityBuildingDef* const pDef = findSelectedBuilding( director );
        if ( const CityZoneDef* const pZone = findSelectedZone( director ) )
        {
            // 끌어 칠하므로 이미 칠한 칸 · 건물 칸은 조용히 넘어간다.
            if ( director.submitPlaceZone( pZone->_id, _cursorTile ) == CityPlaceResult::Ok )
                (void)GameSound::postEvent( _builtSound );
            return;
        }
        if ( pDef == nullptr )
        {
            // 도로는 끌어서 깐다. 이미 도로인 타일은 조용히 넘어간다.
            const CityPlaceResult result = director.submitPlaceRoad( _cursorTile );
            if ( result == CityPlaceResult::NotEnoughMoney || result == CityPlaceResult::BadTerrain )
                SW_LOG_INFO_ID( "City.CannotLayRoad", "[City] cannot lay road at (%#, %#): %#", _cursorTile._x, _cursorTile._y, getEnumName( result ) );
            return;
        }
        const CityPlaceResult result = director.submitPlaceBuilding( pDef->_id, _cursorTile );
        if ( result == CityPlaceResult::Ok )
        {
            SW_LOG_INFO_ID( "City.Built", "[City] built %# at (%#, %#) - $%# left", pDef->_name.c_str(), _cursorTile._x, _cursorTile._y, director.findMoney().value_or( 0 ) );
            (void)GameSound::postEvent( _builtSound );
            return;
        }
        SW_LOG_INFO_ID( "City.CannotBuild", "[City] cannot build %# at (%#, %#): %#", pDef->_name.c_str(), _cursorTile._x, _cursorTile._y, getEnumName( result ) );
        (void)GameSound::postEvent( _blockedSound );
    }

    const CityBuildingDef* CityBuildInputComponent::findSelectedBuilding( const CityBuilderGameModeComponent& director ) const
    {
        const vector<CityBuildingDef>& listBuilding = director.findCatalog()->getBuildings(); // 열린 판은 카탈로그를 쥐고 있다
        const bool                     bBuilding    = 0 < _selectedTool && _selectedTool <= static_cast<int32>( listBuilding.size() );
        return bBuilding ? &listBuilding[static_cast<size_t>( _selectedTool - 1 )] : nullptr;
    }

    const CityZoneDef* CityBuildInputComponent::findSelectedZone( const CityBuilderGameModeComponent& director ) const
    {
        const int32 zone = _selectedTool - 1 - static_cast<int32>( director.findCatalog()->getBuildings().size() );
        return VectorUtil::findAt( director.findCatalog()->getZones(), zone );
    }
} // namespace sw
