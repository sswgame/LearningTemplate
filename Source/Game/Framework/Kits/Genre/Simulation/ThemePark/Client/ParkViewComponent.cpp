#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/ParkViewComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/CoasterCarComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/FlatRideComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/ParkGuestComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {

        struct ParkViewComponentInternal
        {
            static constexpr float32 kHappyThreshold     = 0.6f;
            static constexpr float32 kContentThreshold   = 0.35f;
            static constexpr float32 kPieceOverlap       = 1.05f; ///< 레일 · 승강장 조각이 이웃과 겹치는 비율(틈이 보이지 않게)
            static constexpr float32 kStationWidth       = 2.0f;
            static constexpr float32 kStationSideOffset  = 2.2f; ///< 트랙 가운데에서 승강장까지(m)
            static constexpr float32 kSupportMinUp       = 0.6f; ///< 트랙의 위가 이보다 기울면(뒤집힌 구간) 기둥을 세우지 않는다
            static constexpr float32 kSupportMinHeight   = 1.5f; ///< 레일 밑이 이보다 낮으면 기둥을 세우지 않는다(m)
            static constexpr float32 kPathWidth          = 2.4f;
            static constexpr float32 kPathThickness      = 0.3f;
            static constexpr float32 kMinPathLength      = 0.5f; ///< 이보다 짧은 길은 깔지 않는다(m)
            static constexpr float32 kPickRadius         = 6.0f; ///< 커서 자리에서 이 안의 손님을 고른다(m)
            static constexpr float32 kOrbitMinSpin       = 0.5f; ///< 돌지 않는 놀이기구의 시승 시점이 도는 빠르기(rad/s)
            static constexpr float32 kOrbitRadiusScale   = 0.3f; ///< 시승 시점의 반지름(놀이기구 가로 크기에 곱한다)
            static constexpr float32 kAnimalRingScale    = 0.3f; ///< 동물이 서는 고리의 반지름(우리 가로 크기에 곱한다)
            static constexpr float32 kAnimalLift         = 0.7f; ///< 우리 바닥에서 동물 메시의 가운데까지(m, 키의 절반)
            static constexpr float32 kLitterLift         = 0.3f;
            static constexpr int32   kGuestSpawnPerFrame = 8; ///< 손님 풀을 채울 때 한 프레임에 스폰하는 수

            // 표식은 손님 · 길 프리팹을 크기와 색만 바꿔 쓴다
            inline static const float3 kStaffScale{ 1.2f, 1.2f, 1.2f }; ///< 손님 프리팹과 같은 크기
            inline static const float3 kLitterScale{ 0.5f, 0.3f, 0.5f };
            inline static const float3 kAnimalScale{ 0.5f, 1.4f, 1.5f }; ///< 사슴의 폭 · 키 · 길이(m)

            /** @brief 오브젝트의 메시를 시뮬레이션 자리(절대) · 회전으로 둡니다. 메시가 없으면 nullptr 입니다. */
            static MeshComponent* placeMesh( GameObject* pObject, const float3& position, const float3& rotation )
            {
                MeshComponent* pMesh = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
                if ( pMesh == nullptr )
                    return nullptr;
                pMesh->setZeroOriginPosition( position );
                pMesh->setLocalRotation( rotation );
                return pMesh;
            }
        };
    } // namespace

    ParkViewComponent::ParkViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ParkViewComponent::updateView, &ParkViewComponent::updateInput>() )
        , _listViewObject{}
        , _listRideShown{}
        , _tintCache{}
        , _arrGuestLook{}
        , _bTiltShift{ SW_TRUE }
    {
    }

    ParkViewComponent::~ParkViewComponent() = default;

    void ParkViewComponent::destroyViews( GameObjectManager& manager )
    {
        manager.destroyGameObjects( _listViewObject );
        _listViewObject.clear();
        _listRideShown.clear();
        _listStaffView.clear();
        _listLitterView.clear();
        _listAnimalView.clear();
        _guestPoolCount = 0; // 맞춘 판 번호는 베이스가 플레이 끝에 지운다 — 여기서 지우면 `syncViews` 가 걷은 다음 프레임에 또 걷는다
    }

    const shared_ptr<MaterialInstance>& ParkViewComponent::getGuestVisual( int32 bucket ) const
    {
        return _arrGuestLook[MathUtil::clamp( bucket, 0, 2 )];
    }

    const SRGBColor& ParkViewComponent::getGuestColor( int32 bucket ) const
    {
        if ( bucket <= 0 )
            return _happyColor;
        return bucket == 1 ? _contentColor : _unhappyColor;
    }

    int32 ParkViewComponent::computeHappinessBucket( float32 happiness )
    {
        if ( happiness >= ParkViewComponentInternal::kHappyThreshold )
            return 0;
        return happiness >= ParkViewComponentInternal::kContentThreshold ? 1 : 2;
    }

    void ParkViewComponent::updateView( GameObjectManager& manager, ParkGameModeComponent& director )
    {
        dispatchInput( manager, director );
        syncViews( manager, director );
        syncMarkers( manager, director );
        updateCameraOverride( manager, director );
        updateTiltShift( manager );
        updateGuestHUD( director );
    }

    // ------------------------------------------------------------------------------
    // 입력 → 디렉터 명령
    // ------------------------------------------------------------------------------
    void ParkViewComponent::updateInput( const GameModeInput& input, ParkGameModeComponent& director )
    {
        // 명령이 거절되면(돈 부족 · 짓지 않은 놀이기구) 디렉터가 로그 · 소리로 알린다 — 여기서 따로 할 일이 없다.
        if ( input.wasActionTriggered( _nextRideAction ) )
            selectNextRide( director );
        const vector<ParkGameModeComponent::RidePlacement>& listPlacement = director.getPlacements();
        if ( VectorUtil::isValidIndex( listPlacement, _selectedPlacement ) == false )
            _selectedPlacement = 0; // 배치 데이터가 줄었다(복원한 값) — 열린 공원에는 배치가 하나 이상 있다
        const int32 rideIndex = listPlacement[static_cast<size_t>( _selectedPlacement )]._rideIndex;
        if ( input.wasActionTriggered( _toggleOpenAction ) )
            (void)director.submitToggleRideOpen( rideIndex );
        if ( input.wasActionTriggered( _priceUpAction ) )
            (void)director.submitRidePriceChange( rideIndex, _priceStep );
        if ( input.wasActionTriggered( _priceDownAction ) )
            (void)director.submitRidePriceChange( rideIndex, -_priceStep );
        if ( input.wasActionTriggered( _feeUpAction ) )
            (void)director.submitEntryFeeChange( _entryFeeStep );
        if ( input.wasActionTriggered( _feeDownAction ) )
            (void)director.submitEntryFeeChange( -_entryFeeStep );
        if ( input.wasActionTriggered( _buildAction ) )
            (void)( rideIndex < 0 ? director.submitBuild( _selectedPlacement ) : director.submitBuildCheapest() );
        if ( input.wasActionTriggered( _rideAction ) )
            toggleRide( director );
        if ( input.wasActionTriggered( _pickAction ) )
            pickGuest( input, director );
        if ( input.wasActionTriggered( _nextGuestAction ) )
            selectNextGuest( director );
        if ( input.wasActionTriggered( _hireHandymanAction ) )
            (void)director.submitHireStaff( ParkStaffRole::Handyman );
        if ( input.wasActionTriggered( _hireMechanicAction ) )
            (void)director.submitHireStaff( ParkStaffRole::Mechanic );
        if ( input.wasActionTriggered( _hireEntertainerAction ) )
            (void)director.submitHireStaff( ParkStaffRole::Entertainer );
        if ( input.wasActionTriggered( _hireZookeeperAction ) )
            (void)director.submitHireStaff( ParkStaffRole::Zookeeper );
        if ( input.wasActionTriggered( _buildExhibitAction ) )
            (void)director.submitBuildExhibit();
        if ( input.wasActionTriggered( _improveExhibitAction ) )
            (void)director.submitImproveExhibit();
        if ( input.wasActionTriggered( _thoughtsAction ) )
            logThoughts( director );
        if ( input.wasActionTriggered( _statusAction ) )
            director.logStatus();
    }

    void ParkViewComponent::selectNextRide( const ParkGameModeComponent& director )
    {
        const vector<ParkGameModeComponent::RidePlacement>& listPlacement = director.getPlacements();
        _selectedPlacement                                                = ( _selectedPlacement + 1 ) % static_cast<int32>( listPlacement.size() );
        (void)GameSound::postEvent( _selectSound ); // 소리 번호는 쓰지 않는다
        const ParkGameModeComponent::RidePlacement& placement = listPlacement[static_cast<size_t>( _selectedPlacement )];
        SW_LOG_INFO_ID( "ParkView.Selected", "[Park] selected %# (%#)", placement._ride._name.c_str(), placement._rideIndex >= 0 ? "built" : "not built - build it first" );
    }

    void ParkViewComponent::toggleRide( const ParkGameModeComponent& director )
    {
        const vector<ParkGameModeComponent::RidePlacement>& listPlacement = director.getPlacements();
        const vector<ParkRide>&                             listRide      = director.getSimulation().getRides();
        const auto                                          canRide       = [&listPlacement, &listRide]( int32 placementIndex )
        {
            const int32 rideIndex = listPlacement[static_cast<size_t>( placementIndex )]._rideIndex;
            return rideIndex >= 0 && listRide[static_cast<size_t>( rideIndex )]._bExhibit == SW_FALSE && listRide[static_cast<size_t>( rideIndex )].isStopped() == false;
        };
        if ( _ridingPlacement >= 0 )
        {
            _ridingPlacement = constant::invalid_index::kInt32;
        }
        else if ( VectorUtil::isValidIndex( listPlacement, _selectedPlacement ) && canRide( _selectedPlacement ) )
        {
            _ridingPlacement = _selectedPlacement;
        }
        else
        {
            for ( int32 placementIndex = 0; placementIndex < static_cast<int32>( listPlacement.size() ); ++placementIndex )
            {
                if ( director.findCoasterIndex( placementIndex ).has_value() && canRide( placementIndex ) )
                {
                    _ridingPlacement = placementIndex;
                    break;
                }
            }
        }
        SW_LOG_INFO_ID( "ParkView.RideViewToggled", "[Park] %#", _ridingPlacement >= 0 ? "riding - the ride action again to get off" : "back to the park view" );
    }

    void ParkViewComponent::pickGuest( const GameModeInput& input, const ParkGameModeComponent& director )
    {
        float3 point{};
        if ( input.tryGetCursorPoint( findCameraRig( input.getManager() ), point ) == false )
            return;
        const ParkGuest* pNearest = nullptr;
        float32          best     = ParkViewComponentInternal::kPickRadius * ParkViewComponentInternal::kPickRadius;
        for ( const ParkGuest& guest : director.getSimulation().getGuests() )
        {
            const float32 distance = float3::getHorizontalDistanceSquared( guest._position, point );
            if ( guest._state != ParkGuestState::Left && distance <= best )
            {
                best     = distance;
                pNearest = &guest;
            }
        }
        _selectedGuest = pNearest != nullptr ? pNearest->_id : 0;
    }

    void ParkViewComponent::selectNextGuest( const ParkGameModeComponent& director )
    {
        // 손님 목록은 id 오름차순이다. 고른 것 다음이 없으면 처음으로 돈다.
        uint32 first = 0;
        for ( const ParkGuest& guest : director.getSimulation().getGuests() )
        {
            if ( guest._state == ParkGuestState::Left )
                continue;
            if ( guest._id > _selectedGuest )
            {
                _selectedGuest = guest._id;
                return;
            }
            if ( first == 0 )
                first = guest._id;
        }
        _selectedGuest = first;
    }

    void ParkViewComponent::updateGuestHUD( const ParkGameModeComponent& director )
    {
        const ParkGuest* const pGuest = director.getSimulation().findGuestByID( _selectedGuest );
        _selectedThought              = pGuest != nullptr ? pGuest->_thought : ParkGuestThought::None;
        string status; // 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다
        string choice;
        string thought;
        if ( pGuest == nullptr )
        {
            _selectedGuest = 0; // 공원을 떠났다
            if ( hasHUDViewModel() == false )
                return; // 적은 글이 없어 비울 것도 없다. 있으면 아래에서 빈 세 줄로 비운다
        }
        else
        {
            status                      = SW_LOCALIZED_MESSAGE( "ThemePark", "Guest" )
                                              .addInteger( "id", pGuest->_id )
                                              .addInteger( "happiness", static_cast<int32>( pGuest->getHappiness() * constant::ratio::kPercent<float32> ) )
                                              .addInteger( "cash", pGuest->_cash )
                                              .str();
            const ParkRide* const pRide = VectorUtil::findAt( director.getSimulation().getRides(), pGuest->_targetRideIndex );
            choice                      = SW_LOCALIZED_MESSAGE( "ThemePark", "GuestRides" ).addInteger( "count", pGuest->_rideCount ).addKey( "ride", pRide != nullptr ? pRide->_name.c_str() : "-" ).str();
            thought                     = SW_LOCALIZED_MESSAGE( "ThemePark", "GuestThought" ).addKey( "thought", LocalizedText::makeEnumKey( pGuest->_thought ) ).str();
        }
        ensureHUDViewModel<RunHUDViewModel>().setLines( status, choice, thought );
    }

    void ParkViewComponent::logThoughts( const ParkGameModeComponent& director )
    {
        for ( const ParkGuestThought thought : EnumRange<ParkGuestThought>{} )
        {
            if ( thought == ParkGuestThought::None )
                continue;
            const uint32 count = director.getSimulation().countGuestsThinking( thought );
            if ( count > 0 )
                SW_LOG_INFO_ID( "ParkView.GuestsThink", "[Park] %# guests think: %#", count, getEnumName( thought ) );
        }
    }

    // ------------------------------------------------------------------------------
    // 모습(틱 뒤 · 게임 스레드)
    // ------------------------------------------------------------------------------
    void ParkViewComponent::syncViews( GameObjectManager& manager, const ParkGameModeComponent& director )
    {
        const vector<ParkGameModeComponent::RidePlacement>& listPlacement = director.getPlacements();
        const bool                                          bShownBefore  = isViewRevisionShown();
        if ( consumeViewRevision( director ) )
        {
            // 처음이거나 걷은 뒤, 또는 공원이 복원됐다 — 손님 풀과 지은 것을 모두 다시 세운다. 탑승 중이던 열차는 없는 것으로 친다.
            if ( bShownBefore )
            {
                _ridingPlacement = constant::invalid_index::kInt32;
                _selectedGuest   = 0;
            }
            destroyViews( manager );
            _listRideShown.assign( listPlacement.size(), SW_FALSE );
        }
        growGuestPool( manager, director );
        for ( size_t placementIndex = 0; placementIndex < listPlacement.size(); ++placementIndex )
        {
            if ( listPlacement[placementIndex]._rideIndex < 0 || _listRideShown[placementIndex] == SW_TRUE )
                continue;
            _listRideShown[placementIndex] = SW_TRUE;
            spawnRideView( manager, director, static_cast<int32>( placementIndex ) );
        }
    }

    void ParkViewComponent::growGuestPool( GameObjectManager& manager, const ParkGameModeComponent& director )
    {
        // 최대 손님 수까지 미리 스폰하고 숨긴다(다 채우면 만들고 지우지 않는다). 손님 하나는 뷰 컴포넌트 하나가 시뮬레이션의 같은 번호를 따라간다.
        // 한 프레임에 모두 만들면 공원을 여는 프레임이 최대 손님 수만큼 길어지므로 여러 프레임에 나눈다.
        const GameObjectHandle gameMode  = getOwner().getHandle();
        const ThemeParkRules&  settings  = director.getSimulation().getSettings();
        const int32            poolLimit = MathUtil::min( settings._maxGuests, _guestPoolCount + ParkViewComponentInternal::kGuestSpawnPerFrame );
        for ( ; _guestPoolCount < poolLimit; ++_guestPoolCount )
        {
            const int32    guestIndex = _guestPoolCount;
            GameObject*    pGuest     = spawnView( manager, _guestPrefab, "ParkGuest" );
            MeshComponent* pMesh      = ParkViewComponentInternal::placeMesh( pGuest, settings._gatePosition, float3{ 0.0f, 0.0f, 0.0f } );
            if ( pMesh == nullptr )
                continue;
            if ( _arrGuestLook[0] == nullptr )
            {
                for ( int32 bucket = 0; bucket < 3; ++bucket )
                {
                    _arrGuestLook[bucket] = _tintCache.acquire( pMesh->getMaterial(), getGuestColor( bucket ) );
                }
            }
            if ( _arrGuestLook[0] != nullptr )
                pMesh->setMaterialInstance( _arrGuestLook[0] );
            pMesh->setVisible( false );
            ParkGuestComponent* pView = pGuest->getComponent<ParkGuestComponent>();
            if ( pView != nullptr )
                pView->assignGuest( gameMode, guestIndex );
        }
    }

    void ParkViewComponent::spawnRideView( GameObjectManager& manager, const ParkGameModeComponent& director, int32 placementIndex )
    {
        using Internal                                        = ParkViewComponentInternal;
        const ParkGameModeComponent::RidePlacement& placement = director.getPlacements()[static_cast<size_t>( placementIndex )];
        const float3                                parkRotation{ 0.0f, director.getParkYaw(), 0.0f };
        // 길은 손님이 걷는 자리에 깔린다 — 가판과 놀이기구 땅을 돌아간다.
        vector<float3> listRoute;
        float3         from = director.getSimulation().getSettings()._gatePosition;
        director.findGuestRoute( from, placement._ride._entrance, listRoute );
        for ( const float3& point : listRoute )
        {
            spawnPath( manager, from, point );
            from = point;
        }
        (void)Internal::placeMesh( spawnView( manager, _rideEntrancePrefab, "RideEntrance" ), placement._ride._entrance, parkRotation ); // 자리만 잡는다
        if ( placement._layoutID.empty() )
        {
            GameObject*    pObject = spawnView( manager, _flatRidePrefab, "FlatRide" );
            MeshComponent* pMesh   = Internal::placeMesh( pObject, placement._position + float3{ 0.0f, placement._size._y * 0.5f, 0.0f }, parkRotation );
            if ( pMesh == nullptr )
                return;
            pMesh->setMeshID( placement._shape );
            pMesh->setLocalScale( placement._size );
            if ( _tintCache.apply( *pMesh, placement._color ) == false )
                SW_LOG_ERROR_ONCE_ID( "ParkView.RideWithoutMaterial", "[Park]: prefab '%#' has a mesh without a material - it keeps the prefab colour", _flatRidePrefab.c_str() );
            FlatRideComponent* pView = pObject->getComponent<FlatRideComponent>();
            if ( pView != nullptr )
                pView->assignRide( getOwner().getHandle(), placement._rideIndex, placement._spin, director.getParkYaw() );
            return;
        }
        const optional<int32>     coasterIndex = director.findCoasterIndex( placementIndex );
        const CoasterTrain* const pTrain       = coasterIndex.has_value() ? director.findCoasterTrain( *coasterIndex ) : nullptr;
        if ( pTrain != nullptr )
            spawnCoasterView( manager, *pTrain, *coasterIndex, placement._position._y );
    }

    void ParkViewComponent::spawnCoasterView( GameObjectManager& manager, const CoasterTrain& train, int32 coasterIndex, float32 groundHeight )
    {
        using Internal            = ParkViewComponentInternal;
        const CoasterTrack& track = *train.getTrack();

        // 레일은 2m 마다 트랙 좌표계로 돌린 직선 레일 조각이다(조각 시작점이 원점). 기둥은 8m 마다 레일 밑에서 땅까지 세운다(뒤집힌 구간은 없다).
        // 스테이션 구간은 레일 옆에 승강장을 깐다.
        const float32 pieceLength = _railSpacing * Internal::kPieceOverlap;
        const float3  railScale{ _modelScale, _modelScale, pieceLength / _railPieceLength };
        const float3  stationScale{ Internal::kStationWidth, Internal::kStationWidth, pieceLength };
        float32       nextSupport = 0.0f;
        for ( int32 distanceIndex = 0; static_cast<float32>( distanceIndex ) * _railSpacing < track.getLength(); ++distanceIndex )
        {
            const float32           distance = static_cast<float32>( distanceIndex ) * _railSpacing;
            const CoasterTrackFrame frame    = track.sample( distance );
            const float3            rotation = OrientationUtil::computeEulerFromForwardUp( frame._forward, frame._up );
            const float3            railLift = frame._up * ( _modelScale * _railTopDepth );
            MeshComponent*          pRail    = Internal::placeMesh( spawnView( manager, _railPrefab, "CoasterRail" ), frame._position + railLift, rotation );
            if ( pRail != nullptr )
                pRail->setLocalScale( railScale );
            if ( ( frame._flags & CoasterSegmentFlag::kStation ) != 0 )
            {
                MeshComponent* pStation =
                    Internal::placeMesh( spawnView( manager, _stationPrefab, "CoasterStation" ), frame._position - frame._right * Internal::kStationSideOffset - railLift, rotation );
                if ( pStation != nullptr )
                    pStation->setLocalScale( stationScale );
            }
            const float32 railBottom = frame._position._y - _modelScale * ( _railBottomDepth - _railTopDepth ) - groundHeight;
            const bool    bSupported = distance >= nextSupport && frame._up._y > Internal::kSupportMinUp && railBottom > Internal::kSupportMinHeight;
            if ( bSupported )
            {
                nextSupport             = distance + _supportSpacing;
                MeshComponent* pSupport = Internal::placeMesh( spawnView( manager, _supportPrefab, "CoasterSupport" ),
                                                               float3{ frame._position._x, groundHeight, frame._position._z }, float3{ 0.0f, 0.0f, 0.0f } );
                if ( pSupport != nullptr )
                    pSupport->setLocalScale( float3{ _modelScale, railBottom, _modelScale } );
            }
        }
        const GameObjectHandle gameMode = getOwner().getHandle();
        for ( uint32 carIndex = 0; carIndex < _carCount; ++carIndex )
        {
            GameObject* pCar = spawnView( manager, carIndex == 0 ? _carFrontPrefab : _carPrefab, "CoasterCar" );
            (void)Internal::placeMesh( pCar, train.getFrame()._position, float3{ 0.0f, 0.0f, 0.0f } ); // 기울기는 차량 뷰가 맞춘다
            CoasterCarComponent* pView = pCar != nullptr ? pCar->getComponent<CoasterCarComponent>() : nullptr;
            if ( pView != nullptr )
                pView->assignCar( gameMode, coasterIndex, static_cast<int32>( carIndex ) );
        }
    }

    void ParkViewComponent::spawnPath( GameObjectManager& manager, const float3& from, const float3& to )
    {
        using Internal       = ParkViewComponentInternal;
        const float3  delta  = float3{ to._x - from._x, 0.0f, to._z - from._z };
        const float32 length = delta.getLength();
        if ( length < Internal::kMinPathLength )
            return;
        const float32  yaw   = OrientationUtil::computeYaw( delta );
        MeshComponent* pPath = Internal::placeMesh( spawnView( manager, _pathPrefab, "ParkPath" ), float3{ ( from._x + to._x ) * 0.5f, from._y, ( from._z + to._z ) * 0.5f }, float3{ 0.0f, yaw, 0.0f } );
        if ( pPath != nullptr )
            pPath->setLocalScale( float3{ Internal::kPathWidth, Internal::kPathThickness, length + Internal::kPathWidth } );
    }

    GameObject* ParkViewComponent::spawnView( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName )
    {
        if ( prefab.empty() )
            return nullptr;
        GameObject* const pObject = PrefabCache::spawnInScene( manager, prefab.path(), SpawnLifetime::Derived, pName );
        if ( pObject == nullptr )
            return nullptr;
        pObject->setAlwaysLoaded( true ); // 하위 레벨로 얹은 공원의 모습이다 — 스트리밍하는 바탕 씬의 셀이 삼키지 않는다(하위 레벨 앵커와 같다)
        _listViewObject.push_back( pObject->getHandle() );
        return pObject;
    }

    void ParkViewComponent::updateCameraOverride( GameObjectManager& manager, const ParkGameModeComponent& director )
    {
        using Internal = ParkViewComponentInternal;
        // 탄 동안만 프레임마다 시점을 요청한다 — 내리면 요청이 끊기고 카메라 디렉터가 스스로 원래 프리셋으로 돌아간다.
        const vector<ParkGameModeComponent::RidePlacement>& listPlacement = director.getPlacements();
        if ( VectorUtil::isValidIndex( listPlacement, _ridingPlacement ) == false )
            return;
        const ParkGameModeComponent::RidePlacement& placement = listPlacement[static_cast<size_t>( _ridingPlacement )];
        const ParkRide* const                       pRide     = VectorUtil::findAt( director.getSimulation().getRides(), placement._rideIndex );
        if ( pRide == nullptr || pRide->isStopped() )
        {
            _ridingPlacement = constant::invalid_index::kInt32; // 사고 · 고장 · 닫힘 — 내린다
            return;
        }
        CameraDirectorComponent* const pRig = findCameraRig( manager );
        if ( pRig == nullptr )
            return;
        float3                    eye{};
        float3                    rotation{};
        const optional<int32>     coasterIndex = director.findCoasterIndex( _ridingPlacement );
        const CoasterTrain* const pTrain       = coasterIndex.has_value() ? director.findCoasterTrain( *coasterIndex ) : nullptr;
        if ( pTrain != nullptr )
        {
            // 맨 앞 차량에 탄 시점이다. 롤까지 따라간다(루프에서 하늘이 아래로 온다).
            const CoasterTrackFrame frame = pTrain->getFrame();
            eye                           = frame._position + frame._up * _rideEyeHeight;
            rotation                      = OrientationUtil::computeEulerFromForwardUp( frame._forward, frame._up );
        }
        else
        {
            // 평지 놀이기구는 가장자리에 앉아 돌며 바깥을 본다.
            const float32 angle  = director.getSimulation().getElapsed().count() * MathUtil::max( placement._spin, Internal::kOrbitMinSpin );
            const float32 radius = placement._size._x * Internal::kOrbitRadiusScale;
            const float3  offset{ MathUtil::cos( angle ) * radius, 0.0f, MathUtil::sin( angle ) * radius };
            eye      = placement._position + offset + float3{ 0.0f, placement._size._y + _rideEyeHeight, 0.0f };
            rotation = float3{ 0.0f, OrientationUtil::computeYaw( offset ), 0.0f };
        }
        pRig->requestViewOverride( CameraViewOverride{ manager.getWorldOrigin().toLocal( eye ), rotation, _rideFieldOfView.radians(), _rideFarPlane } );
    }

    CameraDirectorComponent* ParkViewComponent::findCameraRig( GameObjectManager& manager ) const
    {
        GameObject* const pRigObject = manager.resolveGameObject( _cameraRig );
        return pRigObject != nullptr ? pRigObject->getComponent<CameraDirectorComponent>() : nullptr;
    }

    void ParkViewComponent::updateTiltShift( GameObjectManager& manager ) const
    {
        GameObject* const pObject = manager.resolveGameObject( _tiltShiftVolume );
        if ( pObject == nullptr )
            return;
        PostProcessVolumeComponent* const pVolume = pObject->getComponent<PostProcessVolumeComponent>();
        if ( pVolume != nullptr )
            pVolume->setActive( _bTiltShift != SW_FALSE && _ridingPlacement < 0 ); // 시승 시점은 미니어처 초점이 맞지 않는다
    }

    void ParkViewComponent::syncMarkers( GameObjectManager& manager, const ParkGameModeComponent& director )
    {
        using Internal                          = ParkViewComponentInternal;
        const ThemeParkSimulation& simulation   = director.getSimulation();
        vector<float3>&            listPosition = _listMarkerPosition;
        listPosition.clear();
        for ( const ParkStaff& staff : simulation.getStaff() )
        {
            listPosition.push_back( staff._position ); // 사람 메시의 원점은 발밑이다(손님 프리팹과 같다)
        }
        placeMarkers( manager, _listStaffView, listPosition, _staffPrefab, Internal::kStaffScale, _staffColor, "ParkStaff" );
        _staffModelCount = 0;
        for ( size_t index = 0; index < simulation.getStaff().size() && index < _listStaffView.size(); ++index )
        {
            GameObject* const    pObject = manager.resolveGameObject( _listStaffView[index] );
            MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh == nullptr )
                continue;
            if ( pObject->getComponent<MeshImpostorComponent>() != nullptr )
                ++_staffModelCount;
            // 걷는 쪽을 본다(손님과 같다). 서 있으면 마지막 방향을 지킨다.
            const ParkStaff& staff = simulation.getStaff()[index];
            if ( staff._listRoute.empty() )
                continue;
            const float3 move{ staff._listRoute.front()._x - staff._position._x, 0.0f, staff._listRoute.front()._z - staff._position._z };
            if ( move._x * move._x + move._z * move._z > MathUtil::kEpsilon )
                pMesh->setLocalRotation( float3{ 0.0f, OrientationUtil::computeYaw( move ), 0.0f } );
        }

        listPosition.clear();
        for ( const float3& litter : simulation.getLitter() )
        {
            listPosition.push_back( litter + float3{ 0.0f, Internal::kLitterLift, 0.0f } );
        }
        placeMarkers( manager, _listLitterView, listPosition, _pathPrefab, Internal::kLitterScale, _litterColor, "ParkLitter" );

        listPosition.clear();
        for ( const ParkGameModeComponent::RidePlacement& placement : director.getPlacements() )
        {
            const ParkExhibit* const pExhibit = placement._rideIndex >= 0 ? simulation.findExhibit( placement._rideIndex ) : nullptr;
            if ( pExhibit == nullptr )
                continue;
            const float32 radius = placement._size._x * Internal::kAnimalRingScale;
            for ( int32 animal = 0; animal < pExhibit->_animalCount; ++animal )
            {
                const float32 angle = MathUtil::kTwoPi * static_cast<float32>( animal ) / static_cast<float32>( pExhibit->_animalCount );
                listPosition.push_back( placement._position + float3{ MathUtil::cos( angle ) * radius, Internal::kAnimalLift, MathUtil::sin( angle ) * radius } );
            }
            if ( simulation.getRides()[static_cast<size_t>( placement._rideIndex )]._bAnimalLoose != SW_FALSE )
                listPosition.push_back( placement._ride._entrance + float3{ 0.0f, Internal::kAnimalLift, 0.0f } );
        }
        placeMarkers( manager, _listAnimalView, listPosition, _markerPrefab, Internal::kAnimalScale, _animalColor, "ParkAnimal" );
    }

    void ParkViewComponent::placeMarkers( GameObjectManager& manager, vector<GameObjectHandle>& inoutListPool, const vector<float3>& listPosition, const AssetRef<PrefabAsset>& prefab, const float3& scale,
                                          const SRGBColor& color, const utf8* pName )
    {
        // 모자라면 늘리고, 남으면 숨긴다(매 프레임 만들고 지우지 않는다).
        while ( inoutListPool.size() < listPosition.size() )
        {
            GameObject* const    pObject = spawnView( manager, prefab, pName );
            MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh == nullptr )
                return;
            pMesh->setLocalScale( scale );
            (void)_tintCache.apply( *pMesh, color ); // 머티리얼 없는 프리팹은 제 색 그대로다
            MeshImpostorComponent* const pImpostor = pObject->getComponent<MeshImpostorComponent>();
            if ( pImpostor != nullptr )
                pImpostor->setTint( color ); // 멀리서 그리는 카드도 같은 색이다
            inoutListPool.push_back( pObject->getHandle() );
        }
        for ( size_t index = 0; index < inoutListPool.size(); ++index )
        {
            GameObject* const    pObject = manager.resolveGameObject( inoutListPool[index] );
            MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh == nullptr )
                continue;
            const bool bShown = index < listPosition.size();
            pMesh->setVisible( bShown );
            if ( bShown )
                pMesh->setZeroOriginPosition( listPosition[index] );
        }
    }
} // namespace sw
