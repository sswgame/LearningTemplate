#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingLayout.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct HousingLayoutInternal
        {
            /** @brief 방을 채울 때 보는 네 이웃 칸입니다(대각선으로는 벽 사이를 지나지 않는다). */
            static constexpr int32 kNeighbourCount            = 4;
            static constexpr int32 kArrStepX[kNeighbourCount] = { 1, -1, 0, 0 };
            static constexpr int32 kArrStepZ[kNeighbourCount] = { 0, 0, 1, -1 };

            /**
             * @brief 요를 [0, 2π) 로 접습니다. 같은 각이 같은 바이트로 저장되게 한다.
             * @details 나머지(fmod)는 요의 크기와 무관하게 정확하다. 몫을 floor 로 곱해 빼면 큰 날 요(1.5e7 라디안)에서 -1 같은 범위 밖 값이 나왔다. -0 도 0 으로 접는다.
             */
            static float32 wrapYaw( float32 yaw )
            {
                float32 wrapped = MathUtil::fmod( yaw, MathUtil::kTwoPi );
                if ( wrapped < 0.0f )
                    wrapped += MathUtil::kTwoPi;
                return wrapped >= MathUtil::kTwoPi || wrapped == 0.0f ? 0.0f : wrapped;
            }

            /** @brief 내린 칸 좌표를 정수로 바꿉니다. 날 자리(자유 배치 · 지면 투영 · 개발 명령)는 범위가 없어 int32 로 넘치지 않게 부지 한 칸 밖까지로 먼저 자른다(그래도 `OutOfPlot`). NaN 은 -1 이다. */
            static int32 toCellCoordinate( float32 cell, int32 cellCount )
            {
                const float32 upper = static_cast<float32>( cellCount );
                return static_cast<int32>( cell >= -1.0f ? ( cell <= upper ? cell : upper ) : -1.0f );
            }

            /**
             * @brief 부품 기준 XZ 를 요 @p yaw 만큼 돌립니다. `SceneComponent` 의 요(Y 축, 왼손 좌표 — DirectX `RotationY`)와 같은 방향이다.
             * @details 프리팹이 회전 0 으로 저작돼 뷰가 같은 요를 루트에 넣으므로, 소켓도 같은 방향으로 돌아야 그림과 스냅이 맞는다.
             */
            static float2 rotate( const float2& local, float32 yaw )
            {
                const float32 c = MathUtil::cos( yaw );
                const float32 s = MathUtil::sin( yaw );
                return float2{ local._x * c + local._y * s, -local._x * s + local._y * c };
            }

            /** @brief 받침을 잃는지 볼 상대가 놓인 층입니다. 바닥은 같은 층, 구조물은 위층을 받친다. 가구는 아무것도 받치지 않는다(없음). */
            static optional<int32> computeSupportedLevel( const HousingPartDef& part, int32 level )
            {
                switch ( part._layer )
                {
                    case HousingPartLayer::Floor:
                        return level;
                    case HousingPartLayer::Structure:
                        return level + 1;
                    case HousingPartLayer::Furniture:
                    case HousingPartLayer::Count:
                        return nullopt;
                }
                return nullopt;
            }

            /** @brief @p layer 의 부품이 @p other 층의 칸과 겹칠 수 없으면 true 입니다(바닥끼리, 구조물 · 가구끼리). */
            static bool isConflicting( HousingPartLayer layer, HousingPartLayer other )
            {
                const bool bFloor      = layer == HousingPartLayer::Floor;
                const bool bOtherFloor = other == HousingPartLayer::Floor;
                return bFloor == bOtherFloor;
            }
        };
    } // namespace

    HousingLayout::HousingLayout()
        : _settings{}
        , _pCatalog{ nullptr }
        , _pWallet{ nullptr }
        , _pMaterialBag{ nullptr }
        , _land{}
        , _listCellOwner{}
        , _listLockedID{}
        , _listEdit{}
        , _editCursor{ 0 }
        , _revision{ 0 }
        , _bOpenToVisitors{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void HousingLayout::initialize( const HousingPlotDesc& settings, const HousingPartCatalog& catalog, Wallet& wallet )
    {
        _settings = settings;
        _pCatalog = &catalog;
        _pWallet  = &wallet;
        _listPlacement.clear();
        _listLockedID.clear();
        _expansionLevel  = 0;
        _visitCount      = 0;
        _bOpenToVisitors = SW_FALSE;
        _listVisitorID.clear();
        ++_stateRevision;
        _listCellOwner.assign( MathUtil::multiplySize( kEnumCount<HousingPartLayer>, settings._levelCount, settings._sizeX, settings._sizeZ ), 0u );
        clearHistory();
        _placementIDAllocator.restore( 1 );
        ++_revision;
    }

    bool HousingLayout::claimLand( LandRegistry& land, const int2& origin )
    {
        releaseLand();
        StringBuilder<constant::buffer::kMax128> landName;
        landName.appendFormat( "Housing.%#", _settings._plotID.c_str() );
        if ( _land.tryClaimAll( land, origin, hashed_string( landName.view() ), getSizeX(), getSizeZ(), LandTraversal::Walkable ) == false )
        {
            SW_LOG_ERROR_ID( "HousingLayout.LandTaken", "Housing plot '%#': its %#x%# cells at land cell %#,%# are outside the land or used by another kit", _settings._plotID.c_str(), getSizeX(),
                             getSizeZ(), origin._x, origin._y );
            return false;
        }
        return true;
    }

    void HousingLayout::releaseLand()
    {
        const int2 size = _settings.computeMaxSize(); // 내 칸만 놓인다
        _land.releaseRect( 0, 0, size._x - 1, size._y - 1 );
        _land = LandBinding{};
    }

    HousingPlaceResult HousingLayout::buyPlot()
    {
        if ( _pCatalog == nullptr )
            return HousingPlaceResult::UnknownPlot; // 열지 않은 부지
        const bool bPaid = _pWallet->trySpend( _pCatalog->getRoot()._currency, _settings._price );
        return bPaid ? HousingPlaceResult::Ok : HousingPlaceResult::NotEnoughFunds;
    }

    HousingPlaceResult HousingLayout::expand()
    {
        if ( _pCatalog == nullptr )
            return HousingPlaceResult::UnknownPlot;
        if ( _expansionLevel >= static_cast<int32>( _settings._listExpansion.size() ) )
            return HousingPlaceResult::MaxExpansion;
        const int32 price = _settings._listExpansion[static_cast<size_t>( _expansionLevel )]._price;
        if ( _pWallet->canAfford( _pCatalog->getRoot()._currency, price ) == false )
            return HousingPlaceResult::NotEnoughFunds;
        if ( resizeGrid( _expansionLevel + 1 ) == false )
            return HousingPlaceResult::LandTaken;
        (void)_pWallet->trySpend( _pCatalog->getRoot()._currency, price ); // 위에서 낼 수 있음을 봤다
        (void)rebuildOccupancy();                                          // 놓인 것은 그대로고 칸 표만 넓어졌다
        ++_stateRevision;
        ++_revision;
        return HousingPlaceResult::Ok;
    }

    void HousingLayout::setOpenToVisitors( bool bOpen )
    {
        if ( isOpenToVisitors() == bOpen )
            return;
        _bOpenToVisitors = bOpen ? SW_TRUE : SW_FALSE;
        _listVisitorID.clear();
        ++_stateRevision;
        ++_revision;
    }

    HousingPlaceResult HousingLayout::visit( uint64 visitorID )
    {
        if ( _bOpenToVisitors == SW_FALSE )
            return HousingPlaceResult::NotOpen;
        if ( VectorUtil::contains( _listVisitorID, visitorID ) )
            return HousingPlaceResult::Ok;
        if ( static_cast<int32>( _listVisitorID.size() ) >= kMaxVisitors )
            return HousingPlaceResult::VisitorsFull;
        _listVisitorID.push_back( visitorID );
        ++_visitCount;
        ++_stateRevision;
        ++_revision;
        return HousingPlaceResult::Ok;
    }

    bool HousingLayout::resizeGrid( int32 level )
    {
        const int2 size = _settings.computeSize( level );
        if ( _land.isBound() )
        {
            _land.releaseRect( 0, 0, getSizeX() - 1, getSizeZ() - 1 );
            if ( _land.claimRect( 0, 0, size._x - 1, size._y - 1, LandTraversal::Walkable ) == false )
            {
                (void)_land.claimRect( 0, 0, getSizeX() - 1, getSizeZ() - 1, LandTraversal::Walkable ); // 방금 놓은 내 칸이다
                return false;
            }
        }
        _expansionLevel = level;
        _listCellOwner.assign( MathUtil::multiplySize( kEnumCount<HousingPartLayer>, _settings._levelCount, size._x, size._y ), 0u );
        return true;
    }

    size_t HousingLayout::computePlacementInsertIndex( const vector<HousingPlacement>& listPlacement, uint32 placementID )
    {
        const auto iter = VectorUtil::lowerBoundBy<&HousingPlacement::_placementID>( listPlacement, placementID );
        return static_cast<size_t>( iter - listPlacement.begin() );
    }

    const HousingPlacement* HousingLayout::findPlacement( uint32 placementID ) const
    {
        const size_t slot = computePlacementInsertIndex( _listPlacement, placementID );
        return slot < _listPlacement.size() && _listPlacement[slot]._placementID == placementID ? &_listPlacement[slot] : nullptr;
    }

    float3 HousingLayout::computeLocalPosition( const HousingTransform& transform ) const
    {
        const float32 levelHeight = _pCatalog != nullptr ? _pCatalog->getRoot()._levelHeight : 0.0f;
        return float3{ transform._position._x, static_cast<float32>( transform._level ) * levelHeight, transform._position._y };
    }

    bool HousingLayout::projectRay( const float3& localOrigin, const float3& direction, int32 level, float2& outPosition ) const
    {
        if ( _pCatalog == nullptr || MathUtil::abs( direction._y ) < MathUtil::kEpsilon )
            return false;
        const float32 planeY   = static_cast<float32>( level ) * _pCatalog->getRoot()._levelHeight;
        const float32 distance = ( planeY - localOrigin._y ) / direction._y;
        if ( distance < 0.0f )
            return false;
        outPosition = float2{ localOrigin._x + direction._x * distance, localOrigin._z + direction._z * distance };
        return true;
    }

    // ------------------------------------------------------------------------------
    // 스냅과 검증
    // ------------------------------------------------------------------------------
    void HousingLayout::clearHistory()
    {
        _listEdit.clear();
        _editCursor = 0;
    }

    HousingPlacementValidation HousingLayout::snap( const HousingPartDef& part, const HousingCandidate& candidate, uint32 ignoreID ) const
    {
        using Internal = HousingLayoutInternal;
        HousingPlacementValidation check;
        check._transform        = candidate._transform;
        const bool bFreeRefused = _settings._bFreePlacement == false || part._bFreePlacement == false;
        if ( candidate._mode == HousingPlacementMode::Free && bFreeRefused )
        {
            check._result = HousingPlaceResult::FreePlacementNotAllowed;
            return check;
        }
        const HousingPartCatalogRootDef& root = _pCatalog->getRoot();
        // 소켓: 붙는 부품의 같은 종류 소켓(없으면 원점)을 대상 소켓에 맞춘다(발하임 스냅 점과 같은 점 대 점). 날 자리에서 가장 가까운 짝이 반지름 안이면 이긴다.
        if ( part._snapKind.empty() == false )
        {
            float32 bestDistanceSq = root._socketSnapRadius * root._socketSnapRadius;
            // 미리보기는 프레임마다 여기를 지난다. 소켓이 닿을 수 없이 먼 배치는 부품 · 소켓을 보지 않고 거리 하나로 넘긴다.
            const float32 reach   = _pCatalog->computeSocketReach( root._socketSnapRadius );
            const float32 reachSq = reach * reach;
            for ( const HousingPlacement& target : _listPlacement )
            {
                const bool bSameLevel = target._placementID != ignoreID && target._transform._level == candidate._transform._level;
                if ( bSameLevel == false || ( target._transform._position - candidate._transform._position ).getLengthSquared() > reachSq )
                    continue;
                const HousingPartDef* pTargetPart = _pCatalog->findPart( target._partID );
                if ( pTargetPart == nullptr )
                    continue;
                for ( const HousingSocketDef& targetSocket : pTargetPart->_listSocket )
                {
                    if ( targetSocket._kind != part._snapKind )
                        continue;
                    const float2  socketPosition = target._transform._position + Internal::rotate( float2{ targetSocket._position._x, targetSocket._position._z }, target._transform._yaw );
                    const float32 yaw            = Internal::wrapYaw( target._transform._yaw + static_cast<float32>( targetSocket._quarterTurns ) * MathUtil::kHalfPi );
                    bool          bOwnSocket     = false;
                    for ( const HousingSocketDef& ownSocket : part._listSocket )
                    {
                        if ( ownSocket._kind != part._snapKind )
                            continue;
                        bOwnSocket           = true;
                        const float2  center = socketPosition - Internal::rotate( float2{ ownSocket._position._x, ownSocket._position._z }, yaw );
                        const float2  offset = center - candidate._transform._position;
                        const float32 distSq = offset.getLengthSquared();
                        if ( distSq > bestDistanceSq )
                            continue;
                        bestDistanceSq           = distSq;
                        check._transform         = HousingTransform{ center, candidate._transform._level, yaw };
                        check._socketPlacementID = target._placementID;
                    }
                    const float2  offset = socketPosition - candidate._transform._position;
                    const float32 distSq = offset.getLengthSquared();
                    if ( bOwnSocket || distSq > bestDistanceSq )
                        continue;
                    bestDistanceSq           = distSq;
                    check._transform         = HousingTransform{ socketPosition, candidate._transform._level, yaw };
                    check._socketPlacementID = target._placementID;
                }
            }
            if ( check._socketPlacementID != 0 )
                return check;
        }
        if ( candidate._mode == HousingPlacementMode::Free )
        {
            check._transform._yaw = Internal::wrapYaw( check._transform._yaw );
            return check;
        }
        // 격자: 90 도로 맞추고, 돌린 점유 칸의 왼쪽 아래 칸을 반올림해 가운데를 칸에 맞춘다.
        const int32   quarterTurns = MathUtil::roundToInt<int32>( Internal::wrapYaw( check._transform._yaw ) / MathUtil::kHalfPi ) % 4; // 접은 요라 반올림이 int32 안이다
        const bool    bSwapped     = ( quarterTurns % 2 ) == 1;
        const float32 sizeX        = static_cast<float32>( bSwapped ? part._sizeZ : part._sizeX );
        const float32 sizeZ        = static_cast<float32>( bSwapped ? part._sizeX : part._sizeZ );
        const float32 cellMinX     = MathUtil::round( check._transform._position._x / root._cellSize - sizeX * 0.5f );
        const float32 cellMinZ     = MathUtil::round( check._transform._position._y / root._cellSize - sizeZ * 0.5f );
        check._transform._position = float2{ ( cellMinX + sizeX * 0.5f ) * root._cellSize, ( cellMinZ + sizeZ * 0.5f ) * root._cellSize };
        check._transform._yaw      = static_cast<float32>( quarterTurns ) * MathUtil::kHalfPi;
        return check;
    }

    void HousingLayout::computeCells( const HousingPartDef& part, const HousingTransform& transform, int2& outMin, int2& outMax ) const
    {
        using Internal         = HousingLayoutInternal;
        const float32 cellSize = _pCatalog->getRoot()._cellSize;
        const float32 halfX    = static_cast<float32>( part._sizeX ) * cellSize * 0.5f;
        const float32 halfZ    = static_cast<float32>( part._sizeZ ) * cellSize * 0.5f;
        const float32 c        = MathUtil::abs( MathUtil::cos( transform._yaw ) );
        const float32 s        = MathUtil::abs( MathUtil::sin( transform._yaw ) );
        const float32 extentX  = c * halfX + s * halfZ;
        const float32 extentZ  = s * halfX + c * halfZ;
        const float2& center   = transform._position;
        outMin                 = int2{ Internal::toCellCoordinate( MathUtil::floor( ( center._x - extentX ) / cellSize + MathUtil::kCoarseEpsilon ), getSizeX() ),
                                       Internal::toCellCoordinate( MathUtil::floor( ( center._y - extentZ ) / cellSize + MathUtil::kCoarseEpsilon ), getSizeZ() ) };
        outMax                 = int2{ Internal::toCellCoordinate( MathUtil::floor( ( center._x + extentX ) / cellSize - MathUtil::kCoarseEpsilon ), getSizeX() ),
                                       Internal::toCellCoordinate( MathUtil::floor( ( center._y + extentZ ) / cellSize - MathUtil::kCoarseEpsilon ), getSizeZ() ) };
    }

    size_t HousingLayout::computeCellIndex( HousingPartLayer layer, int32 level, int32 x, int32 z ) const
    {
        const size_t levelIndex = static_cast<size_t>( layer ) * static_cast<size_t>( _settings._levelCount ) + static_cast<size_t>( level );
        return ( levelIndex * static_cast<size_t>( getSizeZ() ) + static_cast<size_t>( z ) ) * static_cast<size_t>( getSizeX() ) + static_cast<size_t>( x );
    }

    uint32 HousingLayout::findOwner( HousingPartLayer layer, int32 level, int32 x, int32 z ) const
    {
        return _listCellOwner[computeCellIndex( layer, level, x, z )];
    }

    void HousingLayout::occupy( const HousingPlacement& placement, uint32 owner )
    {
        const HousingPartDef* pPart = _pCatalog->findPart( placement._partID );
        int2                  cellMin;
        int2                  cellMax;
        computeCells( *pPart, placement._transform, cellMin, cellMax );
        for ( int32 z = cellMin._y; z <= cellMax._y; ++z )
        {
            for ( int32 x = cellMin._x; x <= cellMax._x; ++x )
            {
                _listCellOwner[computeCellIndex( pPart->_layer, placement._transform._level, x, z )] = owner;
            }
        }
    }

    bool HousingLayout::isSupported( const HousingPartDef& part, int32 level, const int2& cellMin, const int2& cellMax, uint32 ignoreID ) const
    {
        const bool bFloor = part._layer == HousingPartLayer::Floor;
        if ( bFloor && level == 0 )
            return true; // 땅
        for ( int32 z = cellMin._y; z <= cellMax._y; ++z )
        {
            for ( int32 x = cellMin._x; x <= cellMax._x; ++x )
            {
                const uint32 owner  = bFloor ? findOwner( HousingPartLayer::Structure, level - 1, x, z ) : findOwner( HousingPartLayer::Floor, level, x, z );
                const bool   bHolds = owner != 0 && owner != ignoreID;
                if ( bFloor && bHolds )
                    return true; // 위층 바닥은 벽 하나에 걸치면 선다
                if ( bFloor == false && bHolds == false )
                    return false; // 벽 · 가구는 모든 칸이 바닥 위다
            }
        }
        return bFloor == false;
    }

    HousingPlaceResult HousingLayout::validateFootprint( const HousingPartDef& part, const HousingTransform& transform, uint32 ignoreID, int2& outMin, int2& outMax ) const
    {
        using Internal = HousingLayoutInternal;
        if ( transform._level < 0 || transform._level >= _settings._levelCount )
            return HousingPlaceResult::BadLevel;
        computeCells( part, transform, outMin, outMax );
        const bool bInsidePlot = 0 <= outMin._x && 0 <= outMin._y && outMax._x < getSizeX() && outMax._y < getSizeZ();
        if ( bInsidePlot == false )
            return HousingPlaceResult::OutOfPlot;
        for ( const HousingPartLayer layer : EnumRange<HousingPartLayer>{} )
        {
            if ( Internal::isConflicting( part._layer, layer ) == false )
                continue;
            for ( int32 z = outMin._y; z <= outMax._y; ++z )
            {
                for ( int32 x = outMin._x; x <= outMax._x; ++x )
                {
                    const uint32 owner = findOwner( layer, transform._level, x, z );
                    if ( owner != 0 && owner != ignoreID )
                        return HousingPlaceResult::Overlap;
                }
            }
        }
        return isSupported( part, transform._level, outMin, outMax, ignoreID ) ? HousingPlaceResult::Ok : HousingPlaceResult::NoSupport;
    }

    bool HousingLayout::supportsOthers( const HousingPlacement& placement ) const
    {
        using Internal                  = HousingLayoutInternal;
        const HousingPartDef* pPart     = _pCatalog->findPart( placement._partID );
        const optional<int32> heldLevel = Internal::computeSupportedLevel( *pPart, placement._transform._level );
        if ( heldLevel.has_value() == false || *heldLevel >= _settings._levelCount )
            return false;
        // 이 부품에 기댈 수 있는 것은 제 발자국 칸에 걸친 것뿐이다. 배치 전체가 아니라 칸 주인만 본다(부지를 통째로 비우는 일이 배치² 가 되지 않는다).
        int2 ownMin;
        int2 ownMax;
        computeCells( *pPart, placement._transform, ownMin, ownMax );
        uint32 checkedOwner = 0; // 방금 본 주인. 큰 부품은 이어진 칸에 같은 번호로 나온다
        for ( const HousingPartLayer layer : EnumRange<HousingPartLayer>{} )
        {
            // 같은 층의 바닥끼리 · 위층의 벽 · 가구는 이 부품에 기대지 않는다(겹침 규칙의 반대).
            if ( Internal::isConflicting( pPart->_layer, layer ) )
                continue;
            for ( int32 z = ownMin._y; z <= ownMax._y; ++z )
            {
                for ( int32 x = ownMin._x; x <= ownMax._x; ++x )
                {
                    const uint32 owner    = findOwner( layer, *heldLevel, x, z );
                    const bool   bChecked = owner == placement._placementID || owner == checkedOwner;
                    if ( owner == 0 || bChecked )
                        continue;
                    checkedOwner                             = owner;
                    const HousingPlacement* const pOther     = findPlacement( owner );
                    const HousingPartDef* const   pOtherPart = pOther != nullptr ? _pCatalog->findPart( pOther->_partID ) : nullptr;
                    if ( pOtherPart == nullptr )
                        continue;
                    int2 cellMin;
                    int2 cellMax;
                    computeCells( *pOtherPart, pOther->_transform, cellMin, cellMax );
                    if ( isSupported( *pOtherPart, pOther->_transform._level, cellMin, cellMax, placement._placementID ) == false )
                        return true;
                }
            }
        }
        return false;
    }

    int32 HousingLayout::computeDecorScore() const
    {
        int32 score = 0;
        for ( const HousingPlacement& placement : _listPlacement )
        {
            const HousingPartDef* pPart = _pCatalog != nullptr ? _pCatalog->findPart( placement._partID ) : nullptr;
            if ( pPart != nullptr )
                score += pPart->_decor;
        }
        return score;
    }

    void HousingLayout::computeRooms( vector<HousingRoom>& outListRoom ) const
    {
        outListRoom.clear();
        if ( _pCatalog == nullptr )
            return;
        using Internal      = HousingLayoutInternal;
        const int32   sizeX = getSizeX();
        const int32   sizeZ = getSizeZ();
        vector<uint8> listVisited;
        vector<int2>  listStack;
        for ( int32 level = 0; level < _settings._levelCount; ++level )
        {
            listVisited.assign( MathUtil::multiplySize( sizeX, sizeZ ), SW_FALSE );
            for ( int32 cell = 0; cell < sizeX * sizeZ; ++cell )
            {
                const int2 start{ cell % sizeX, cell / sizeX };
                const bool bInterior = findOwner( HousingPartLayer::Floor, level, start._x, start._y ) != 0 && findOwner( HousingPartLayer::Structure, level, start._x, start._y ) == 0;
                if ( listVisited[static_cast<size_t>( cell )] == SW_TRUE || bInterior == false )
                    continue;
                HousingRoom room;
                room._level    = level;
                bool bEnclosed = true;
                listStack.assign( 1, start );
                listVisited[static_cast<size_t>( cell )] = SW_TRUE;
                while ( listStack.empty() == false )
                {
                    const int2 current = listStack.back();
                    listStack.pop_back();
                    ++room._cellCount;
                    for ( const HousingPartLayer layer : { HousingPartLayer::Floor, HousingPartLayer::Furniture } )
                    {
                        // 겹친 번호는 방을 다 채운 뒤 한 번에 걷는다(칸마다 목록을 훑으면 칸 × 방의 배치 수다)
                        const uint32 owner = findOwner( layer, level, current._x, current._y );
                        if ( owner != 0 )
                            room._listPlacementID.push_back( owner );
                    }
                    for ( int32 direction = 0; direction < Internal::kNeighbourCount; ++direction )
                    {
                        const int2 next{ current._x + Internal::kArrStepX[direction], current._y + Internal::kArrStepZ[direction] };
                        const bool bInside = 0 <= next._x && next._x < sizeX && 0 <= next._y && next._y < sizeZ;
                        if ( bInside && findOwner( HousingPartLayer::Structure, level, next._x, next._y ) != 0 )
                            continue; // 벽 · 문
                        if ( bInside == false || findOwner( HousingPartLayer::Floor, level, next._x, next._y ) == 0 )
                        {
                            bEnclosed = false; // 열린 곳으로 샌다 — 끝까지 채워 같은 덩어리를 다시 보지 않는다
                            continue;
                        }
                        const size_t slot = MathUtil::multiplySize( next._y, sizeX ) + static_cast<size_t>( next._x );
                        if ( listVisited[slot] == SW_FALSE )
                        {
                            listVisited[slot] = SW_TRUE;
                            listStack.push_back( next );
                        }
                    }
                }
                if ( bEnclosed == false )
                    continue;
                VectorUtil::sortUnique( room._listPlacementID );
                for ( const uint32 placementID : room._listPlacementID )
                {
                    const HousingPartDef* pPart = _pCatalog->findPart( findPlacement( placementID )->_partID );
                    room._decor += pPart->_decor;
                    if ( pPart->_function != HousingFurnitureFunction::None )
                        room._functionMask |= 1u << static_cast<uint32>( pPart->_function );
                }
                outListRoom.push_back( std::move( room ) );
            }
        }
    }

    HousingPlacementValidation HousingLayout::evaluate( const HousingCandidate& candidate ) const
    {
        const HousingPartDef* pPart = _pCatalog != nullptr ? _pCatalog->findPart( candidate._partID ) : nullptr;
        if ( pPart == nullptr )
        {
            HousingPlacementValidation check;
            check._result    = HousingPlaceResult::UnknownPart;
            check._transform = candidate._transform;
            return check;
        }
        HousingPlacementValidation check = snap( *pPart, candidate, 0 );
        check._cost                      = pPart->_cost;
        if ( check._result != HousingPlaceResult::Ok )
            return check;
        check._result = validateFootprint( *pPart, check._transform, 0, check._cellMin, check._cellMax );
        if ( check._result != HousingPlaceResult::Ok )
            return check;
        const bool bShortFunds = pPart->_cost > 0 && _pWallet->canAfford( _pCatalog->getRoot()._currency, pPart->_cost ) == false;
        if ( bShortFunds )
            check._result = HousingPlaceResult::NotEnoughFunds;
        else if ( hasMaterials( pPart->_materials ) == false )
            check._result = HousingPlaceResult::NotEnoughMaterials;
        return check;
    }

    bool HousingLayout::hasMaterials( const ItemStackList& materials ) const
    {
        return materials.isEmpty() || ( _pMaterialBag != nullptr && _pMaterialBag->hasItems( materials ) );
    }

    // ------------------------------------------------------------------------------
    // 편집 — 놓기 · 치우기 · 옮기기와 그 역
    // ------------------------------------------------------------------------------
    HousingPlaceResult HousingLayout::tryInsert( const HousingPlacement& placement, int64 charge, const ItemStackList& materials )
    {
        const HousingPartDef* pPart = _pCatalog->findPart( placement._partID );
        if ( pPart == nullptr )
            return HousingPlaceResult::UnknownPart; // 이력의 부품이 다시 읽은 카탈로그에서 빠졌다
        int2                     cellMin;
        int2                     cellMax;
        const HousingPlaceResult result = validateFootprint( *pPart, placement._transform, 0, cellMin, cellMax );
        if ( result != HousingPlaceResult::Ok )
            return result;
        if ( hasMaterials( materials ) == false )
            return HousingPlaceResult::NotEnoughMaterials; // 돈보다 먼저 본다 — 어느 것도 내지 않고 거절한다
        if ( charge > 0 )
        {
            if ( _pWallet->trySpend( _pCatalog->getRoot()._currency, charge ) == false )
                return HousingPlaceResult::NotEnoughFunds;
        }
        for ( const ItemStack& item : materials.getItems() )
        {
            (void)_pMaterialBag->consumeItem( item._itemID, item._count ); // 위에서 수를 확인했다
        }
        _listPlacement.insert( _listPlacement.begin() + static_cast<ptrdiff_t>( computePlacementInsertIndex( _listPlacement, placement._placementID ) ), placement );
        occupy( placement, placement._placementID );
        ++_revision;
        return HousingPlaceResult::Ok;
    }

    HousingPlaceResult HousingLayout::tryRemove( uint32 placementID, int64 refund, const ItemStackList& materials )
    {
        const HousingPlacement* pPlacement = findPlacement( placementID );
        if ( pPlacement == nullptr )
            return HousingPlaceResult::UnknownPlacement;
        if ( _pCatalog->findPart( pPlacement->_partID ) == nullptr )
            return HousingPlaceResult::UnknownPart;
        if ( supportsOthers( *pPlacement ) )
            return HousingPlaceResult::SupportsOthers;
        if ( VectorUtil::contains( _listLockedID, placementID ) )
            return HousingPlaceResult::InUse;
        if ( materials.isEmpty() == false )
        {
            vector<InventorySlot> listStack;
            for ( const ItemStack& item : materials.getItems() )
            {
                InventorySlot stack;
                stack._itemID = item._itemID;
                stack._count  = item._count;
                listStack.push_back( stack );
            }
            if ( _pMaterialBag == nullptr || _pMaterialBag->addStacks( listStack ) == false )
                return HousingPlaceResult::NoRoomForRefund;
        }
        if ( refund > 0 )
            _pWallet->add( _pCatalog->getRoot()._currency, refund );
        occupy( *pPlacement, 0 );
        VectorUtil::removeAt( _listPlacement, static_cast<size_t>( pPlacement - _listPlacement.data() ) );
        ++_revision;
        return HousingPlaceResult::Ok;
    }

    HousingPlaceResult HousingLayout::tryRelocate( uint32 placementID, const HousingTransform& transform )
    {
        const HousingPlacement* pPlacement = findPlacement( placementID );
        if ( pPlacement == nullptr )
            return HousingPlaceResult::UnknownPlacement;
        const HousingPartDef* pPart = _pCatalog->findPart( pPlacement->_partID );
        if ( pPart == nullptr )
            return HousingPlaceResult::UnknownPart;
        if ( supportsOthers( *pPlacement ) )
            return HousingPlaceResult::SupportsOthers;
        int2                     cellMin;
        int2                     cellMax;
        const HousingPlaceResult result = validateFootprint( *pPart, transform, placementID, cellMin, cellMax );
        if ( result != HousingPlaceResult::Ok )
            return result;
        HousingPlacement& moved = _listPlacement[static_cast<size_t>( pPlacement - _listPlacement.data() )];
        occupy( moved, 0 );
        moved._transform = transform;
        occupy( moved, placementID );
        ++_revision;
        return HousingPlaceResult::Ok;
    }

    void HousingLayout::computeResidents( const vector<hashed_string>& listPetID, vector<const HousingResidentDef*>& outListResident ) const
    {
        outListResident.clear();
        vector<HousingRoom> listRoom;
        computeRooms( listRoom );
        vector<uint8> listTaken( listRoom.size(), SW_FALSE );
        for ( const HousingResidentDef& resident : _pCatalog->getResidents() )
        {
            if ( resident._petID.empty() == false && VectorUtil::contains( listPetID, resident._petID ) == false )
                continue;
            for ( size_t index = 0; index < listRoom.size(); ++index )
            {
                const HousingRoom& room     = listRoom[index];
                const bool         bBedroom = listTaken[index] == SW_FALSE && room.hasFunction( HousingFurnitureFunction::Bed );
                if ( bBedroom == false || room._decor < resident._minDecor )
                    continue;
                listTaken[index] = SW_TRUE;
                outListResident.push_back( &resident );
                break;
            }
        }
    }

    void HousingLayout::setSwitched( uint32 placementID, bool bSwitchedOn )
    {
        const HousingPlacement* pPlacement = findPlacement( placementID );
        if ( pPlacement == nullptr || pPlacement->_bSwitchedOn == bSwitchedOn )
            return;
        _listPlacement[static_cast<size_t>( pPlacement - _listPlacement.data() )]._bSwitchedOn = bSwitchedOn;
        ++_revision;
    }

    void HousingLayout::recordEdit( const Edit& edit )
    {
        _listEdit.resize( _editCursor ); // 새 편집은 다시 할 것을 버린다
        VectorUtil::pushKeepingLast( _listEdit, edit, _settings._historyLimit );
        _editCursor = static_cast<uint32>( _listEdit.size() );
    }

    HousingPlaceResult HousingLayout::place( const HousingCandidate& candidate, uint32& outPlacementID )
    {
        const HousingPlacementValidation check = evaluate( candidate );
        if ( check._result != HousingPlaceResult::Ok )
            return check._result;
        HousingPlacement placement;
        placement._placementID             = _placementIDAllocator.getNextValue();
        placement._partID                  = candidate._partID;
        placement._partVersion             = _pCatalog->findPart( candidate._partID )->_version;
        placement._transform               = check._transform;
        const ItemStackList&     materials = _pCatalog->findPart( candidate._partID )->_materials;
        const HousingPlaceResult result    = tryInsert( placement, check._cost, materials );
        if ( result != HousingPlaceResult::Ok )
            return result;
        static_cast<void>( _placementIDAllocator.allocate() );
        Edit edit;
        edit._kind      = EditKind::Place;
        edit._after     = placement;
        edit._amount    = check._cost;
        edit._materials = materials;
        recordEdit( edit );
        outPlacementID = placement._placementID;
        return HousingPlaceResult::Ok;
    }

    HousingPlaceResult HousingLayout::remove( uint32 placementID )
    {
        const HousingPlacement* pPlacement = findPlacement( placementID );
        if ( pPlacement == nullptr )
            return HousingPlaceResult::UnknownPlacement;
        const HousingPartDef* pPart = _pCatalog->findPart( pPlacement->_partID );
        if ( pPart == nullptr )
            return HousingPlaceResult::UnknownPart;
        const HousingPlacement removed = *pPlacement; // 지우면 포인터가 무효다
        const int64            refund  = MathUtil::roundToIntClamped<int64>( MathUtil::floor( static_cast<float32>( pPart->_cost ) * pPart->_refundRatio ) );
        ItemStackList          materialRefund;
        for ( const ItemStack& item : pPart->_materials.getItems() )
        {
            materialRefund.addItem( item._itemID, MathUtil::roundToIntClamped<int32>( MathUtil::floor( static_cast<float32>( item._count ) * pPart->_refundRatio ) ) );
        }
        const HousingPlaceResult result = tryRemove( placementID, refund, materialRefund );
        if ( result != HousingPlaceResult::Ok )
            return result;
        Edit edit;
        edit._kind      = EditKind::Remove;
        edit._before    = removed;
        edit._amount    = refund;
        edit._materials = materialRefund;
        recordEdit( edit );
        return HousingPlaceResult::Ok;
    }

    HousingPlaceResult HousingLayout::move( uint32 placementID, const HousingTransform& rawTransform, HousingPlacementMode mode )
    {
        const HousingPlacement* pPlacement = findPlacement( placementID );
        if ( pPlacement == nullptr )
            return HousingPlaceResult::UnknownPlacement;
        const HousingPartDef* pPart = _pCatalog->findPart( pPlacement->_partID );
        if ( pPart == nullptr )
            return HousingPlaceResult::UnknownPart;
        HousingCandidate candidate;
        candidate._partID                      = pPlacement->_partID;
        candidate._transform                   = rawTransform;
        candidate._mode                        = mode;
        const HousingPlacementValidation check = snap( *pPart, candidate, placementID );
        if ( check._result != HousingPlaceResult::Ok )
            return check._result;
        const HousingPlacement   before = *pPlacement;
        const HousingPlaceResult result = tryRelocate( placementID, check._transform );
        if ( result != HousingPlaceResult::Ok )
            return result;
        Edit edit;
        edit._kind             = EditKind::Move;
        edit._before           = before;
        edit._after            = before;
        edit._after._transform = check._transform;
        recordEdit( edit );
        return HousingPlaceResult::Ok;
    }

    HousingPlaceResult HousingLayout::undo()
    {
        if ( canUndo() == false )
            return HousingPlaceResult::NothingToUndo;
        const Edit&        edit   = _listEdit[_editCursor - 1];
        HousingPlaceResult result = HousingPlaceResult::Ok;
        switch ( edit._kind )
        {
            case EditKind::Place:
                result = tryRemove( edit._after._placementID, edit._amount, edit._materials );
                break;
            case EditKind::Remove:
                result = tryInsert( edit._before, edit._amount, edit._materials );
                break;
            case EditKind::Move:
                result = tryRelocate( edit._before._placementID, edit._before._transform );
                break;
        }
        if ( result == HousingPlaceResult::Ok )
            --_editCursor;
        return result;
    }

    HousingPlaceResult HousingLayout::redo()
    {
        if ( canRedo() == false )
            return HousingPlaceResult::NothingToRedo;
        const Edit&        edit   = _listEdit[_editCursor];
        HousingPlaceResult result = HousingPlaceResult::Ok;
        switch ( edit._kind )
        {
            case EditKind::Place:
                result = tryInsert( edit._after, edit._amount, edit._materials );
                break;
            case EditKind::Remove:
                result = tryRemove( edit._before._placementID, edit._amount, edit._materials );
                break;
            case EditKind::Move:
                result = tryRelocate( edit._after._placementID, edit._after._transform );
                break;
        }
        if ( result == HousingPlaceResult::Ok )
            ++_editCursor;
        return result;
    }

    // ------------------------------------------------------------------------------
    // 상태
    // ------------------------------------------------------------------------------
    void HousingLayout::logBrokenPlacement( const HousingPlacement& placement, HousingPlaceResult result ) const
    {
        SW_LOG_ERROR_ID( "HousingLayout.SavedPlacementBreaksRules", "Housing plot '%#': saved placement %# ('%#') is %# under the current rules - the save is refused", _settings._plotID.c_str(),
                         placement._placementID, placement._partID.c_str(), getEnumName( result ) );
    }

    bool HousingLayout::rebuildOccupancy()
    {
        std::fill( _listCellOwner.begin(), _listCellOwner.end(), 0u );
        // 1) 부지 · 층 · 겹침을 보며 모두 채운다. 2) 다 채운 뒤 받침을 본다(위층 바닥이 아래 벽보다 앞 id 일 수 있다).
        for ( const HousingPlacement& placement : _listPlacement )
        {
            const HousingPartDef* pPart = _pCatalog->findPart( placement._partID );
            int2                  cellMin;
            int2                  cellMax;
            HousingPlaceResult    result = validateFootprint( *pPart, placement._transform, 0, cellMin, cellMax );
            if ( result == HousingPlaceResult::NoSupport )
                result = HousingPlaceResult::Ok; // 받침은 2) 에서 본다
            if ( result != HousingPlaceResult::Ok )
            {
                logBrokenPlacement( placement, result );
                return false;
            }
            occupy( placement, placement._placementID );
        }
        for ( const HousingPlacement& placement : _listPlacement )
        {
            const HousingPartDef* pPart = _pCatalog->findPart( placement._partID );
            int2                  cellMin;
            int2                  cellMax;
            computeCells( *pPart, placement._transform, cellMin, cellMax );
            if ( isSupported( *pPart, placement._transform._level, cellMin, cellMax, 0 ) == false )
            {
                logBrokenPlacement( placement, HousingPlaceResult::NoSupport );
                return false;
            }
        }
        return true;
    }

    bool HousingLayout::validatePlacements()
    {
        if ( _pCatalog == nullptr )
            return false; // initialize 전에는 부품을 찾을 수 없다
        uint32 previousID = 0;
        for ( HousingPlacement& placement : _listPlacement )
        {
            // id 는 오름차순이고 다음 id 보다 작다 — 겹치거나 앞지른 id 는 불러온 뒤 놓은 것과 부딪힌다.
            if ( ( previousID < placement._placementID && placement._placementID < _placementIDAllocator.getNextValue() ) == false )
            {
                SW_LOG_ERROR_ID( "HousingLayout.SavedPlacementIDInvalid", "Housing plot '%#': saved placement id %# is out of order or not below the next id %#", _settings._plotID.c_str(),
                                 placement._placementID, _placementIDAllocator.getNextValue() );
                return false;
            }
            previousID                  = placement._placementID;
            const HousingPartDef* pPart = _pCatalog->findPart( placement._partID );
            if ( pPart == nullptr )
            {
                // 지운 부품은 이어받은 부품의 지금 판으로 읽는다. 이어받은 것이 없으면 콘텐츠 누락이라 거절한다(조용히 빼면 그 가구가 사라진다).
                pPart = _pCatalog->findReplacement( placement._partID );
                if ( pPart == nullptr )
                {
                    SW_LOG_ERROR_ID( "HousingLayout.SavedPartUnknown", "Housing plot '%#': saved placement %# uses part '%#', which the catalog neither has nor replaces - the save is refused",
                                     _settings._plotID.c_str(), placement._placementID, placement._partID.c_str() );
                    return false;
                }
                placement._partID      = pPart->_id;
                placement._partVersion = pPart->_version;
                continue;
            }
            if ( placement._partVersion < pPart->_minLoadVersion || placement._partVersion > pPart->_version )
            {
                SW_LOG_ERROR_ID( "HousingLayout.SavedPartVersionUnsupported", "Housing plot '%#': saved placement %# has part '%#' version %#, but the catalog reads versions %#..%# - the save is refused",
                                 _settings._plotID.c_str(), placement._placementID, placement._partID.c_str(), placement._partVersion, pPart->_minLoadVersion, pPart->_version );
                return false;
            }
            placement._partVersion = pPart->_version;
        }
        return rebuildOccupancy();
    }

    bool HousingLayout::applyPlacements( uint32 nextPlacementID, vector<HousingPlacement> listPlacement )
    {
        if ( nextPlacementID == 0 ) // 0 은 무효 id 라 할당기가 받지 않는다(빈 저장본의 다음 id 0 도 거절한다)
            return false;
        vector<HousingPlacement> listPrevious = std::move( _listPlacement );
        const uint32             previousNext = _placementIDAllocator.getNextValue();
        _listPlacement                        = std::move( listPlacement );
        _placementIDAllocator.restore( nextPlacementID );
        if ( validatePlacements() )
        {
            clearHistory();
            ++_revision;
            return true;
        }
        _listPlacement = std::move( listPrevious );
        _placementIDAllocator.restore( previousNext );
        (void)rebuildOccupancy(); // 앞 목록은 이미 검사를 지났다 — 칸만 되돌린다
        return false;
    }

    void HousingLayout::collectHistoryTargets( bool bRedo, vector<HousingTransform>& outListTarget ) const
    {
        if ( bRedo ? canRedo() == false : canUndo() == false )
            return;
        const Edit& edit = _listEdit[bRedo ? _editCursor : _editCursor - 1];
        switch ( edit._kind )
        {
            case EditKind::Place:
            {
                outListTarget.push_back( edit._after._transform );
                break;
            }
            case EditKind::Remove:
            {
                outListTarget.push_back( edit._before._transform );
                break;
            }
            case EditKind::Move:
            {
                outListTarget.push_back( edit._before._transform );
                outListTarget.push_back( edit._after._transform );
                break;
            }
        }
    }

    void HousingLayout::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        hashed_string plotID = _settings._plotID;
        io.value( plotID );
        const bool bReadOk = io.isReading() && io.isOk();
        if ( bReadOk && plotID != _settings._plotID )
        {
            SW_LOG_ERROR_ID( "HousingLayout.SavedPlotDiffers", "Housing plot '%#': the save belongs to plot '%#' - refused", _settings._plotID.c_str(), plotID.c_str() );
            io.fail();
            return;
        }
        const int32 openLevel = _expansionLevel;
        io.reflected( *this ); // 배치(안쪽 구조체 칸 — id ≥ 1, 층 · 요 ≥ 0)와 다음 배치 id · 확장 단계는 리플렉션 상태 칸이다. 실수의 NaN · 무한은 읽기가 거절한다
        if ( io.isWriting() || io.isOk() == false )
            return;
        const int32 savedLevel = _expansionLevel;
        _expansionLevel        = openLevel; // 칸 표 · 땅은 아직 열려 있던 단계다
        if ( io.validate( savedLevel <= static_cast<int32>( _settings._listExpansion.size() ) && resizeGrid( savedLevel ) ) == false )
            return;
        for ( const HousingPlacement& placement : _listPlacement )
        {
            io.validate( placement._partID.empty() == false && placement._transform._yaw < MathUtil::kTwoPi ); // 열린 위 끝 · 빈 이름만 손으로
        }
        if ( io.validate( validatePlacements() ) == false )
            return;
        clearHistory();
        ++_stateRevision;
        ++_revision;
    }
} // namespace sw
