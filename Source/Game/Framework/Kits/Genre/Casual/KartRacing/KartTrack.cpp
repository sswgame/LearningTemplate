#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

namespace sw
{
    namespace
    {
        struct KartTrackInternal
        {
            static constexpr float32 kMinSegmentLength = 1.0e-4f;

            /** @brief 중심선 꺾은선 투영을 트랙 투영(옆 비킴 포함)으로 바꿉니다. */
            static KartTrackProjection toTrackProjection( const SplineProjection& hit, const float3& position )
            {
                KartTrackProjection result;
                result._position = hit._position;
                result._tangent  = hit._flatTangent;
                result._distance = hit._distance;
                result._offset   = hit.computeOffset( position );
                result._segment  = static_cast<int32>( hit._span );
                return result;
            }

            /** @brief 수평 외적(z 성분의 부호)을 반환합니다. 선분 교차 검사에 씁니다. */
            static float32 computeFlatCross( float32 ax, float32 az, float32 bx, float32 bz ) { return ax * bz - az * bx; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    KartTrack::KartTrack()
        : _def{}
        , _spline{}
        , _listGate{}
        , _listItemBoxPosition{}
        , _listCoinPosition{}
        , _listBoostPad{}
        , _revision{}
    {
    }

    bool KartTrack::initialize( const KartTrackDef& def )
    {
        _def = def;
        _spline.clear();
        if ( def._listControlPoint.size() < 3 || def._width <= 0.0f )
        {
            SW_LOG_WARNING_ID( "KartTrack.TrackNeedsLeastControl", "track '%#' needs at least 3 control points and a positive width", def._id.c_str() );
            return rebuildFromSpline();
        }
        // 조절점 i 와 i+1 사이를 i-1, i+2 를 이웃으로 보간하는 닫힌 곡선이다. 표를 못 만들면 빈 곡선으로 아래에서 거절된다.
        if ( _spline.initialize( def._listControlPoint, SplineKind::CatmullRom, true, MathUtil::max( 1, def._samplesPerSegment ) ) == false )
            _spline.clear();
        return rebuildFromSpline();
    }

    bool KartTrack::initialize( const KartTrackDef& def, const SplinePath& spline )
    {
        _def                   = def;
        _spline                = spline;
        const bool bClosedLoop = spline.isClosed() && spline.isValid();
        if ( bClosedLoop == false || def._width <= 0.0f )
        {
            SW_LOG_WARNING_ID( "KartTrack.SplineNotClosed", "track '%#' needs a closed spline centre line and a positive width", def._id.c_str() );
            _spline.clear();
        }
        return rebuildFromSpline();
    }

    bool KartTrack::rebuildFromSpline()
    {
        _revision = IdentityToken::make();
        _listGate.clear();
        _listItemBoxPosition.clear();
        _listCoinPosition.clear();
        _listBoostPad.clear();
        const vector<float32> listDefCheckpoint = _def._listCheckpoint;
        _def._listCheckpoint.clear();
        if ( _spline.isValid() == false )
            return false; // 까닭은 부른 쪽이 남겼다
        if ( getLength() < KartTrackInternal::kMinSegmentLength )
        {
            // 조절점이 모두 한 자리면 길이 0 이다. 거리 감기와 문이 뜻을 잃어 경기가 끝나지 않는다.
            SW_LOG_WARNING_ID( "KartTrack.TrackHasNoLength", "track '%#' has no length - its control points are all at one spot", _def._id.c_str() );
            _spline.clear();
            return false;
        }

        // 문: 결승선(0) 다음에 체크포인트를 거리 순으로 둔다.
        vector<float32> listCheckpoint = listDefCheckpoint;
        VectorUtil::sort( listCheckpoint );
        _listGate.push_back( makeGate( 0.0f ) );
        for ( const float32 fraction : listCheckpoint )
        {
            if ( fraction <= 0.0f || fraction >= 1.0f )
            {
                SW_LOG_WARNING_ID( "KartTrack.TrackCheckpointOutsideSkipped", "track '%#': checkpoint at %# is outside (0, 1) - skipped", _def._id.c_str(), fraction );
                continue;
            }
            _def._listCheckpoint.push_back( fraction );
            _listGate.push_back( makeGate( fraction * getLength() ) );
        }

        // 아이템 상자와 부스트 패드를 거리로 바꾼다.
        for ( const KartItemBoxDef& box : _def._listItemBox )
        {
            _listItemBoxPosition.push_back( sample( box._at * getLength() ).makePoint( box._offset ) );
        }
        for ( const KartCoinDef& coin : _def._listCoin )
        {
            _listCoinPosition.push_back( sample( coin._at * getLength() ).makePoint( coin._offset ) );
        }
        for ( const KartBoostPadDef& pad : _def._listBoostPad )
        {
            KartBoostPad boostPad;
            boostPad._def      = pad;
            boostPad._distance = wrapDistance( pad._at * getLength() );
            _listBoostPad.push_back( boostPad );
        }
        return true;
    }

    KartTrackProjection KartTrack::project( const float3& position ) const
    {
        if ( isValid() == false )
            return KartTrackProjection{};
        return KartTrackInternal::toTrackProjection( _spline.projectFlatOnTable( position ), position );
    }

    KartTrackProjection KartTrack::project( const float3& position, float32 hintDistance, float32 searchRange ) const
    {
        if ( isValid() == false )
            return KartTrackProjection{};
        return KartTrackInternal::toTrackProjection( _spline.projectFlatOnTable( position, hintDistance, searchRange ), position );
    }

    KartTrackFrame KartTrack::sample( float32 distance ) const
    {
        KartTrackFrame frame;
        if ( isValid() == false )
            return frame;
        const SplineProjection hit = _spline.sampleOnTable( distance );
        frame._position            = hit._position;
        frame._tangent             = hit._flatTangent;
        frame._right               = hit.getFlatRight();
        return frame;
    }

    float32 KartTrack::wrapDistance( float32 distance ) const
    {
        return _spline.wrapDistance( distance );
    }

    float32 KartTrack::computeSignedGap( float32 fromDistance, float32 toDistance ) const
    {
        float32 gap = wrapDistance( toDistance - fromDistance );
        if ( gap > getLength() * 0.5f )
            gap -= getLength();
        return gap;
    }

    float32 KartTrack::computeHeadingChange( float32 distance, float32 ahead ) const
    {
        const float3 fromTangent = sample( distance )._tangent;
        const float3 toTangent   = sample( distance + ahead )._tangent;
        return MathUtil::deltaAngle( OrientationUtil::computeYaw( fromTangent ), OrientationUtil::computeYaw( toTangent ) );
    }

    int32 KartTrack::computeGateCrossing( int32 gateIndex, const float3& from, const float3& to ) const
    {
        const KartTrackGate* const pGate = VectorUtil::findAt( _listGate, gateIndex );
        if ( pGate == nullptr )
            return 0;
        const KartTrackGate& gate  = *pGate;
        const float32        moveX = to._x - from._x;
        const float32        moveZ = to._z - from._z;
        const float32        gateX = gate._right._x - gate._left._x;
        const float32        gateZ = gate._right._z - gate._left._z;
        const float32        denom = KartTrackInternal::computeFlatCross( moveX, moveZ, gateX, gateZ );
        if ( MathUtil::abs( denom ) < KartTrackInternal::kMinSegmentLength )
            return 0;
        // from + move*s = left + gate*u, s ∈ (0, 1], u ∈ [0, 1] 이다. 엔드포인트에서 시작한 이동은 이미 지난 것이므로 0 은 뺀다.
        const float32 offsetX = gate._left._x - from._x;
        const float32 offsetZ = gate._left._z - from._z;
        const float32 moveT   = KartTrackInternal::computeFlatCross( offsetX, offsetZ, gateX, gateZ ) / denom;
        const float32 gateT   = KartTrackInternal::computeFlatCross( offsetX, offsetZ, moveX, moveZ ) / denom;
        const bool    bHit    = 0.0f < moveT && moveT <= 1.0f && 0.0f <= gateT && gateT <= 1.0f;
        if ( bHit == false )
            return 0;
        return moveX * gate._forward._x + moveZ * gate._forward._z >= 0.0f ? 1 : -1;
    }

    optional<int32> KartTrack::findBoostPadAt( const float3& position ) const
    {
        if ( _listBoostPad.empty() )
            return nullopt;
        const KartTrackProjection projection = project( position );
        for ( size_t padIndex = 0; padIndex < _listBoostPad.size(); ++padIndex )
        {
            const KartBoostPad& pad   = _listBoostPad[padIndex];
            const float32       along = MathUtil::abs( computeSignedGap( pad._distance, projection._distance ) );
            const float32       side  = MathUtil::abs( projection._offset - pad._def._offset );
            if ( along <= pad._def._length * 0.5f && side <= pad._def._width * 0.5f )
                return static_cast<int32>( padIndex );
        }
        return nullopt;
    }

    bool KartTrack::applyBoostPad( KinematicVehicleMotor& motor, int32& inoutLastPad ) const
    {
        const optional<int32> pad  = motor.isAirborne() ? nullopt : findBoostPadAt( motor.getPosition() );
        const bool            bNew = pad.has_value() && *pad != inoutLastPad;
        if ( motor.isAirborne() == false )
            inoutLastPad = pad.value_or( constant::invalid_index::kInt32 ); // 저장 상태 칸(`KartRacer::_lastBoostPad`)의 "패드 밖"
        if ( bNew == false )
            return false;
        const KartBoostPadDef& def = _listBoostPad[static_cast<size_t>( *pad )]._def;
        motor.startBoost( def._duration, -1 );
        if ( def._launchSpeed > 0.0f )
            motor.launch( def._launchSpeed, def._glideGravity );
        return true;
    }

    optional<float32> KartTrack::collectCoin( const float3& position, int32& inoutLastCoin, int32& inoutCoinCount ) const
    {
        const int32 coinCount = static_cast<int32>( _listCoinPosition.size() );
        for ( int32 coin = 0; coin < coinCount; ++coin )
        {
            const bool bNew = coin != inoutLastCoin && float3::getHorizontalDistanceSquared( position, _listCoinPosition[static_cast<size_t>( coin )] ) <= _def._coinReach * _def._coinReach;
            if ( bNew == false )
                continue;
            inoutLastCoin = coin;
            if ( inoutCoinCount >= _def._coinLimit )
                return nullopt;
            ++inoutCoinCount;
            return 1.0f + _def._coinSpeedBonus * static_cast<float32>( inoutCoinCount );
        }
        return nullopt;
    }

    bool KartTrack::isOnRoad( const float3& position ) const
    {
        return MathUtil::abs( project( position )._offset ) <= _def._width * 0.5f;
    }

    float32 KartTrack::sampleHeight( float32 x, float32 z ) const
    {
        return project( float3{ x, 0.0f, z } )._position._y;
    }

    VehicleSurface KartTrack::sampleSurface( float32 x, float32 z ) const
    {
        VehicleSurface surface;
        if ( isValid() == false )
            return surface;
        const KartTrackProjection projection = project( float3{ x, 0.0f, z } );
        surface._rollingResistance           = _def._rollingResistance;
        if ( MathUtil::abs( projection._offset ) > _def._width * 0.5f )
            surface._speedScale = _def._offroadScale;
        for ( const KartSurfaceZoneDef& zone : _def._listSurfaceZone )
        {
            if ( isInZone( zone, projection ) )
            {
                surface._speedScale        = MathUtil::min( surface._speedScale, zone._speedScale );
                surface._gripScale         = MathUtil::min( surface._gripScale, zone._gripScale );
                surface._gravityScale      = MathUtil::min( surface._gravityScale, zone._gravityScale );
                surface._rollingResistance = zone._rollingResistance;
            }
        }
        return surface;
    }

    bool KartTrack::isInZone( const KartSurfaceZoneDef& zone, const KartTrackProjection& projection ) const
    {
        const bool bAlong = isWithinSpan( projection._distance, zone._from * getLength(), zone._to * getLength() );
        return bAlong && zone._minOffset <= projection._offset && projection._offset <= zone._maxOffset;
    }

    const KartSurfaceZoneDef* KartTrack::findZoneAt( const float3& position, KartZoneKind kind ) const
    {
        if ( isValid() == false )
            return nullptr;
        const KartTrackProjection projection = project( position );
        for ( const KartSurfaceZoneDef& zone : _def._listSurfaceZone )
        {
            if ( zone._kind == kind && isInZone( zone, projection ) )
                return &zone;
        }
        return nullptr;
    }

    KartTrackGate KartTrack::makeGate( float32 distance ) const
    {
        const KartTrackFrame frame     = sample( distance );
        const float32        halfWidth = _def._width * 0.5f + MathUtil::max( 0.0f, _def._gateMargin );
        KartTrackGate        gate;
        gate._distance = wrapDistance( distance );
        gate._forward  = frame._tangent;
        gate._left     = frame.makePoint( -halfWidth );
        gate._right    = frame.makePoint( halfWidth );
        return gate;
    }

    bool KartTrack::isWithinSpan( float32 distance, float32 fromDistance, float32 toDistance ) const
    {
        // 한 바퀴를 모두 덮는 구간(0..1)은 감으면 길이 0 이 된다.
        if ( toDistance - fromDistance >= getLength() )
            return true;
        const float32 span = wrapDistance( toDistance - fromDistance );
        return wrapDistance( distance - fromDistance ) <= span;
    }

    bool KartTrackDef::applyRoad( const SplineRoadShape* pRoad )
    {
        if ( pRoad != nullptr )
            _width = pRoad->_profile._width;
        for ( KartSurfaceZoneDef& zone : _listSurfaceZone )
        {
            if ( zone._section.empty() )
                continue;
            const SplineRoadSection* const pSection = pRoad != nullptr ? pRoad->findSection( zone._section ) : nullptr;
            if ( pSection == nullptr )
            {
                SW_LOG_ERROR_ID( "KartRacing.RoadSectionMissing", "track '%#': surface zone reads road section '%#' but there is no scene road or it has no such section", _id.c_str(), zone._section.c_str() );
                return false;
            }
            zone._from = pSection->_from;
            zone._to   = pSection->_to;
        }
        return true;
    }

    // ------------------------------------------------------------------------------
    // 카탈로그
    // ------------------------------------------------------------------------------

    XMLElementReadResult KartTrackCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 트랙을 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<KartTrackCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&KartTrackCatalog::loadTrack>( "Track" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool KartTrackCatalog::loadTrack( const XMLNode& trackNode, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<KartTrackDef>( trackNode, context );
        for ( const XMLNode node : trackNode.children() )
        {
            if ( node.isNamed( "Point" ) )
            {
                auto [point, bPointRead] = XMLFields::readProperties<KartTrackPointDef>( node, context );
                bValid                   = bPointRead && bValid;
                def._listControlPoint.push_back( float3{ point._x, point._y, point._z } );
            }
            else if ( node.isNamed( "Checkpoint" ) )
            {
                auto [checkpoint, bCheckpointRead] = XMLFields::readProperties<KartCheckpointDef>( node, context );
                bValid                             = bCheckpointRead && bValid;
                def._listCheckpoint.push_back( checkpoint._at );
            }
            else if ( node.isNamed( "ItemBox" ) )
            {
                auto [box, bBoxRead] = XMLFields::readProperties<KartItemBoxDef>( node, context );
                bValid               = bBoxRead && bValid;
                def._listItemBox.push_back( box );
            }
            else if ( node.isNamed( "Coin" ) )
            {
                auto [coin, bCoinRead] = XMLFields::readProperties<KartCoinDef>( node, context );
                bValid                 = bCoinRead && bValid;
                def._listCoin.push_back( coin );
            }
            else if ( node.isNamed( "BoostPad" ) )
            {
                auto [pad, bPadRead] = XMLFields::readProperties<KartBoostPadDef>( node, context );
                bValid               = bPadRead && bValid;
                def._listBoostPad.push_back( pad );
            }
            else if ( node.isNamed( "Surface" ) )
            {
                auto [zone, bZoneRead] = XMLFields::readProperties<KartSurfaceZoneDef>( node, context );
                bValid                 = bZoneRead && bValid;
                if ( zone._section.empty() && zone._from == zone._to )
                {
                    context.addError( "KartTrack.SurfaceNeedsSpan", "track '%#' has a <Surface> with neither a from/to span nor a road section", def._id.c_str() );
                    bValid = false;
                }
                def._listSurfaceZone.push_back( zone );
            }
            else
            {
                context.addError( "KartTrack.TrackUnknownChild", "track '%#' has an unknown child <%#>", def._id.c_str(), node.getName() );
                bValid = false;
            }
        }
        // 점이 없는 트랙은 씬의 스플라인을 중심선으로 쓴다(`KartGameModeComponent` 의 Scene Spline). 한두 점은 곡선이 되지 않는다.
        if ( def._listControlPoint.empty() == false && def._listControlPoint.size() < 3 )
        {
            context.addError( "KartTrack.TrackNeedsMorePoint", "track '%#' needs 3 or more <Point>", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, *this );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<KartTrackCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( KartTrackCatalog, KartTrackCatalog, SW_KIT_API, KartTrackCatalog::kAssetType.withLoader( AssetTypeLoader::of<KartTrackCatalog>( MemoryTag::Game ) ) );
} // namespace sw
