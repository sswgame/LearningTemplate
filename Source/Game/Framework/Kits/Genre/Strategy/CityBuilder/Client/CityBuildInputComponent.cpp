/**
 * @file CityBuildInputComponent.cpp
 * @brief 도시 건설 키트의 클라이언트 쪽 입력 — 이 화면의 사람이 도구(도로 · 건물)를 고르고 포인터 아래 칸에 짓고 허물며 시간 · 현황 · 자동 계획 입력을 디렉터(`CityBuilderGameModeComponent`)의 명령으로 넘기고, 도시 알림을 소리로 냅니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_CityBuilder`, 전용 서버는 짓지 않는다). 디렉터의 명령과 읽기 API 만 쓰고 도시(규칙)를 직접 고치지 않는다.
 *          디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 언리얼의 PlayerController 자리다.
 *          명령은 틱 뒤 게임 스레드에서 낸다. 이 컴포넌트는 `PostUpdate` 라 디렉터 걸음 · 카메라 뒤에 돌아, 이번 프레임의 시점으로 칸을 고르고 지은 것은 다음 걸음부터 돈다.
 *          고른 도구는 이 화면 사람의 것이라 판 상태(디렉터)가 아니라 이 컴포넌트의 구간이다 — 세이브 · 핫 리로드는 넘기고 전용 서버의 판 상태에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/ICityAutoPlanner.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/IGroundBoxSource.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CityBuildInputComponent
     * @brief 이 화면의 도구 고르기와 짓기 · 허물기 입력입니다. 도구 번호는 0 이 도로, 그 뒤는 카탈로그 건물 순서, 마지막이 구역 순서입니다.
     */
    REFLECT( Category = "CityBuilder", DisplayName = "City Build Input",
             Tooltip = "Client side of a city: picks a tool and sends building, demolishing and speed input to the city game mode on the same object" )
    class CityBuildInputComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 도구 · 커서는 틱 뒤 게임 스레드에서만 바뀝니다 — 커서 뷰가 병렬 틱에서 읽어도 됩니다. */
        static constexpr bool kTickReadSafe = true;
        /** @brief 고른 도구를 코덱 상태 바이트로만 싣습니다(`io.reflected`) — 스냅숏 · 핫 리로드가 이 코덱으로 되돌린다. */
        static constexpr bool kStateBytesRoot = true;

        explicit CityBuildInputComponent( GameObject& owner );
        ~CityBuildInputComponent() override;

        /** @brief 틱 그룹은 뷰의 `PostUpdate` 입니다. 입력 액션이 맵에 모두 있는지 봅니다(빠지면 오류를 남기고 입력을 읽지 않는다). */
        void onBeginPlay() override;

        /** @brief 고른 도구를 씁니다(`ComponentStateCodec::captureObject`). */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

        // ---- 커서 뷰 · 감시 값이 읽는 것 ----
        /** @brief 커서가 땅 위에 있으면 true 이고 고른 것이 차지할 땅의 중심과 크기를 채웁니다(`IGroundBoxSource`). */
        [[nodiscard]] bool tryGetGroundBox( float2& outCenter, float2& outSize ) const;
        /** @brief 포인터 아래 땅 칸의 X · Z(도시 행)입니다. 포인터가 땅 밖이면 값이 없다. */
        FUNCTION( Watch = "City.CursorCellX", Tooltip = "Ground tile X under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellX() const;
        FUNCTION( Watch = "City.CursorCellZ", Tooltip = "Ground tile Z (city row) under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellZ() const;

    private:
        /** @brief 틱 뒤 게임 스레드: 알림을 소리로 내고, 시간이 흐르는 동안 입력을 명령으로 바꿉니다. */
        void updateInput( GameObjectManager& manager, CityBuilderGameModeComponent& director );
        void submitInput( const GameModeInput& inputMap, CityBuilderGameModeComponent& director );
        void updateTool( const CityBuilderGameModeComponent& director, const GameModeInput& inputMap );
        /** @brief 포인터 아래 칸을 고릅니다. 카메라 리그가 없거나 땅 밖이면 커서가 없다. */
        void updateCursor( GameObjectManager& manager, const CityBuilderGameModeComponent& director, const GameModeInput& inputMap );
        /** @brief 커서 칸에 고른 것을 짓습니다. */
        void placeSelected( CityBuilderGameModeComponent& director );
        /** @brief 고른 건물입니다. 도로 · 구역 도구면 nullptr 입니다. */
        const CityBuildingDef* findSelectedBuilding( const CityBuilderGameModeComponent& director ) const;
        /** @brief 고른 구역입니다. 구역 도구가 아니면 nullptr 입니다. */
        const CityZoneDef* findSelectedZone( const CityBuilderGameModeComponent& director ) const;

    private:
        PROPERTY( Category = "Scene", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent the pointer is picked through" )
        GameObjectHandle _cameraRig{};
        // ---- 입력 액션 — 이름은 입력 맵(팩의 묶음)의 액션이다. 모두 필수다 ----
        PROPERTY( Category = "Input Actions", DisplayName = "Place", Tooltip = "Builds the selected tool at the cursor; the road tool keeps laying while held" )
        hashed_string _placeAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Demolish", Tooltip = "Demolishes the building or the road at the cursor" )
        hashed_string _demolishAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Next Tool" )
        hashed_string _nextToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Previous Tool" )
        hashed_string _previousToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Road Tool" )
        hashed_string _roadToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Toggle Auto Plan" )
        hashed_string _autoPlanAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Speed Actions", Tooltip = "Pause, faster and slower" )
        GameSpeedActions _speedActions{};
        PROPERTY( Category = "Input Actions", DisplayName = "Status", Tooltip = "Logs the city status" )
        hashed_string _statusAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Trade", Tooltip = "Opens the next neighbour trade deal, or closes all" )
        hashed_string _tradeAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Disaster", Tooltip = "Strikes the next disaster of the catalog" )
        hashed_string _disasterAction{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Select Sound" )
        hashed_string _selectSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Built Sound" )
        hashed_string _builtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Blocked Sound" )
        hashed_string _blockedSound{};

        PROPERTY( Interface = IGroundBoxSource )
        GroundBoxPort<CityBuildInputComponent> _cursorBoxPort{ *this }; ///< 짓기 커서 표시(`GroundBoxViewComponent`)가 읽는다
        PROPERTY( NoSave )
        int2 _cursorTile;
        PROPERTY( NoSave )
        int32 _cursorSize; ///< 고른 것의 크기(타일 수)
        PROPERTY( RuntimeState, Watch = "City.Tool", Tooltip = "Selected build tool (0 road, then the catalog buildings in order)" )
        int32 _selectedTool{ 0 }; ///< 카탈로그 밖 번호는 다음 입력이 도로로 되돌린다
        PROPERTY( NoSave )
        uint8 _bActionsValid : 1;
        PROPERTY( NoSave )
        uint8                  _bCursorValid : 1;
        [[maybe_unused]] uint8 _reserved     : 6;
    };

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
        const InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        const bool                  bValid = pInput != nullptr && pInput->getInputMap().getDef().hasAllActions( { &_placeAction, &_demolishAction, &_nextToolAction, &_previousToolAction, &_roadToolAction, &_autoPlanAction,
                                                                                                                  &_speedActions._pause, &_speedActions._faster, &_speedActions._slower, &_statusAction, &_tradeAction, &_disasterAction },
                                                                                                                "CityBuildInputComponent" );
        _bActionsValid                     = bValid ? SW_TRUE : SW_FALSE;
    }

    void CityBuildInputComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    bool CityBuildInputComponent::tryGetGroundBox( float2& outCenter, float2& outSize ) const
    {
        if ( _bCursorValid == SW_FALSE )
            return false;
        const float32 extent = static_cast<float32>( _cursorSize );
        outCenter            = float2{ static_cast<float32>( _cursorTile._x ) + extent * 0.5f, static_cast<float32>( _cursorTile._y ) + extent * 0.5f };
        outSize              = float2{ extent, extent };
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
        dispatchInput( manager, director );
    }

    void CityBuildInputComponent::submitInput( const GameModeInput& inputMap, CityBuilderGameModeComponent& director )
    {
        if ( _bActionsValid == SW_FALSE )
            return;
        // 카메라 이동과 확대는 리그가 읽는다. 키는 입력 맵이 정한다.
        updateTool( director, inputMap );
        // 받지 않는 디렉터가 있다(거절은 디렉터가 정한다).
        inputMap.submitSpeedActions( director, _speedActions );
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

    void CityBuildInputComponent::updateCursor( GameObjectManager& manager, const CityBuilderGameModeComponent& director, const GameModeInput& inputMap )
    {
        _bCursorValid                             = SW_FALSE;
        const CameraDirectorComponent* const pRig = CameraDirectorComponent::findOnObject( manager, _cameraRig );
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
                SW_LOG_INFO_ID( "City.CannotLayRoad", "[City] cannot lay road at (%#, %#): %#", _cursorTile._x, _cursorTile._y, EnumNameCache::getEnumName( result ) );
            return;
        }
        const CityPlaceResult result = director.submitPlaceBuilding( pDef->_id, _cursorTile );
        if ( result == CityPlaceResult::Ok )
        {
            SW_LOG_INFO_ID( "City.Built", "[City] built %# at (%#, %#) - $%# left", pDef->_name.c_str(), _cursorTile._x, _cursorTile._y, director.findMoney().value_or( 0 ) );
            (void)GameSound::postEvent( _builtSound );
            return;
        }
        SW_LOG_INFO_ID( "City.CannotBuild", "[City] cannot build %# at (%#, %#): %#", pDef->_name.c_str(), _cursorTile._x, _cursorTile._y, EnumNameCache::getEnumName( result ) );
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

#include "CityBuildInputComponent.cpp.gen.inl"
