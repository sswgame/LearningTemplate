#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/World/Spline/ArcLengthSpan.h"

namespace sw
{
    namespace
    {
        struct CoasterTrackInternal
        {
            static constexpr float32 kSmoothStepSlopeScale  = 6.0f; ///< 스무스스텝 3t² − 2t³ 의 도함수 6t(1 − t)
            static constexpr float32 kHermiteSquareWeight   = 3.0f; ///< 에르미트 기저 2u³ − 3u² + 1 과 −2u³ + 3u² 의 u² 계수
            static constexpr float32 kClosedLoopSlack       = 10.0f;
            static constexpr float32 kTangentScale          = 1.2f;
            static constexpr float32 kLengthEstimateScale   = 1.6f;
            static constexpr float32 kMinSectionLength      = 0.1f;
            static constexpr float32 kBankEaseSpan          = 0.2f;
            static constexpr float32 kLoopBottomRadiusScale = 1.4f;
            static constexpr float32 kLoopTopRadiusScale    = 0.6f;
            static constexpr float32 kLoopArcMargin         = 1.1f;

            static float32 smoothStepSlope( float32 t ) { return kSmoothStepSlopeScale * t * ( 1.0f - t ); }

            /** @brief @p up 을 @p tangent 에 직교하는 단위 벡터로 맞춥니다. 퇴화하면 @p fallback 을 반환합니다. */
            static float3 orthogonalize( const float3& up, const float3& tangent, const float3& fallback )
            {
                return ( up - tangent * up.dot( tangent ) ).normalizedOr( fallback, MathUtil::kEpsilon );
            }

            /** @brief 요 @p heading(라디안)의 수평 앞쪽과 오른쪽을 반환합니다. */
            static float3 getForwardOf( float32 heading ) { return OrientationUtil::computeLookDirection( heading, 0.0f ); }
            static float3 getRightOf( float32 heading ) { return float3{ MathUtil::cos( heading ), 0.0f, -MathUtil::sin( heading ) }; }

            static uint8 getFlagsOf( CoasterPieceKind type )
            {
                switch ( type )
                {
                    case CoasterPieceKind::Station:
                        return CoasterSegmentFlag::kStation;
                    case CoasterPieceKind::LiftHill:
                        return CoasterSegmentFlag::kLift;
                    case CoasterPieceKind::Brakes:
                        return CoasterSegmentFlag::kBrake;
                    case CoasterPieceKind::Booster:
                        return CoasterSegmentFlag::kBooster;
                    case CoasterPieceKind::Straight:
                    case CoasterPieceKind::Drop:
                    case CoasterPieceKind::Hill:
                    case CoasterPieceKind::TurnLeft:
                    case CoasterPieceKind::TurnRight:
                    case CoasterPieceKind::Loop:
                        return CoasterSegmentFlag::kNone;
                }
                return CoasterSegmentFlag::kNone;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // CoasterTrack
    // ------------------------------------------------------------------------------
    CoasterTrack::CoasterTrack()
        : _listPoint{}
        , _length{ 0.0f }
        , _maxHeight{ 0.0f }
        , _minHeight{ 0.0f }
        , _bClosed{ SW_FALSE }
    {
    }

    void CoasterTrack::clear()
    {
        _listPoint.clear();
        _length    = 0.0f;
        _maxHeight = 0.0f;
        _minHeight = 0.0f;
        _bClosed   = SW_FALSE;
    }

    void CoasterTrack::appendPoint( const float3& position, const float3& up, uint8 flags )
    {
        const bool bDuplicate = _listPoint.empty() == false &&
                                float3::getDistance( _listPoint.back()._position, position ) < MathUtil::kLooseEpsilon;
        if ( bDuplicate )
            return;
        Point point;
        point._position = position;
        point._up       = up;
        point._flags    = flags;
        _listPoint.push_back( point );
    }

    void CoasterTrack::finalize( bool bClosed )
    {
        _bClosed = bClosed ? SW_TRUE : SW_FALSE;
        // 닫힌 회로에서 마지막 점이 첫 점과 같으면 한 점으로 본다.
        const bool bLastIsFirst = bClosed && _listPoint.size() > 2 &&
                                  float3::getDistance( _listPoint.back()._position, _listPoint.front()._position ) < MathUtil::kLooseEpsilon * CoasterTrackInternal::kClosedLoopSlack;
        if ( bLastIsFirst )
            _listPoint.pop_back();

        const size_t pointCount = _listPoint.size();
        _length                 = 0.0f;
        if ( pointCount < 2 )
            return;

        _maxHeight = _listPoint[0]._position._y;
        _minHeight = _listPoint[0]._position._y;
        for ( size_t pointIndex = 0; pointIndex < pointCount; ++pointIndex )
        {
            Point& point    = _listPoint[pointIndex];
            point._distance = _length;
            if ( pointIndex + 1 < pointCount )
                _length += float3::getDistance( point._position, _listPoint[pointIndex + 1]._position );
            _maxHeight = MathUtil::max( _maxHeight, point._position._y );
            _minHeight = MathUtil::min( _minHeight, point._position._y );
        }
        if ( bClosed )
            _length += float3::getDistance( _listPoint.back()._position, _listPoint.front()._position );

        // 접선은 이웃 점의 중심 차분으로 구한다. 닫힌 회로는 감아서 구하고, 열린 트랙의 끝은 한쪽 차분으로 구한다.
        float3 previousUp{ 0.0f, 1.0f, 0.0f };
        for ( size_t pointIndex = 0; pointIndex < pointCount; ++pointIndex )
        {
            const bool   bFirst        = pointIndex == 0;
            const bool   bLast         = pointIndex + 1 == pointCount;
            const size_t previousIndex = bFirst ? ( bClosed ? pointCount - 1 : 0 ) : pointIndex - 1;
            const size_t nextIndex     = bLast ? ( bClosed ? 0 : pointIndex ) : pointIndex + 1;
            Point&       point         = _listPoint[pointIndex];
            point._tangent             = ( _listPoint[nextIndex]._position - _listPoint[previousIndex]._position ).normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kEpsilon );
            point._up                  = CoasterTrackInternal::orthogonalize( point._up, point._tangent, previousUp );
            previousUp                 = point._up;
        }
    }

    float32 CoasterTrack::wrapDistance( float32 distance ) const
    {
        return ArcLengthSpan::wrapDistance( distance, _length, _bClosed == SW_TRUE );
    }

    CoasterTrackFrame CoasterTrack::sample( float32 distance ) const
    {
        CoasterTrackFrame frame;
        const size_t      pointCount = _listPoint.size();
        if ( pointCount < 2 )
        {
            if ( pointCount == 1 )
                frame._position = _listPoint[0]._position;
            return frame;
        }

        const ArcLengthSpan span  = ArcLengthSpan::findSpan( _listPoint, &Point::_distance, wrapDistance( distance ), _length, _bClosed == SW_TRUE );
        const Point&        from  = _listPoint[span._index];
        const Point&        to    = _listPoint[span._nextIndex];
        const float32       alpha = span._alpha;

        frame._position = from._position + ( to._position - from._position ) * alpha;
        frame._forward  = ( from._tangent + ( to._tangent - from._tangent ) * alpha ).normalizedOr( from._tangent, MathUtil::kEpsilon );
        const float3 up = ( from._up + ( to._up - from._up ) * alpha ).normalizedOr( from._up, MathUtil::kEpsilon );
        frame._up       = CoasterTrackInternal::orthogonalize( up, frame._forward, from._up );
        frame._right    = frame._up.cross( frame._forward );
        frame._flags    = from._flags;
        return frame;
    }

    // ------------------------------------------------------------------------------
    // CoasterTrackBuilder
    // ------------------------------------------------------------------------------
    CoasterTrackBuilder::CoasterTrackBuilder()
        : _listPoint{}
        , _startPosition{}
        , _position{}
        , _startHeading{ 0.0f }
        , _heading{ 0.0f }
    {
        reset( float3{ 0.0f, 0.0f, 0.0f }, 0.0f );
    }

    void CoasterTrackBuilder::reset( const float3& startPosition, float32 startHeadingDegrees )
    {
        _listPoint.clear();
        _startPosition = startPosition;
        _position      = startPosition;
        _startHeading  = startHeadingDegrees * MathUtil::kDegreeToRadian;
        _heading       = _startHeading;
        appendPoint( _position, computeForward(), 0.0f, CoasterSegmentFlag::kNone );
    }

    void CoasterTrackBuilder::appendPiece( const CoasterTrackPiece& piece )
    {
        // 시작점은 첫 조각의 구간이다. 스테이션에서 멈춰 출발하는 열차가 그 위치의 표시(스테이션 구동)를 받아야 움직인다.
        if ( _listPoint.size() == 1 )
            _listPoint[0]._flags = CoasterTrackInternal::getFlagsOf( piece._type );
        switch ( piece._type )
        {
            case CoasterPieceKind::TurnLeft:
            {
                appendTurn( piece, -1.0f );
                break;
            }
            case CoasterPieceKind::TurnRight:
            {
                appendTurn( piece, 1.0f );
                break;
            }
            case CoasterPieceKind::Loop:
            {
                appendLoop( piece );
                break;
            }
            case CoasterPieceKind::Station:
            case CoasterPieceKind::Straight:
            case CoasterPieceKind::LiftHill:
            case CoasterPieceKind::Drop:
            case CoasterPieceKind::Hill:
            case CoasterPieceKind::Brakes:
            case CoasterPieceKind::Booster:
            {
                appendProfile( piece._length, piece._height, piece._type, CoasterTrackInternal::getFlagsOf( piece._type ) );
                break;
            }
        }
    }

    void CoasterTrackBuilder::appendPieces( const vector<CoasterTrackPiece>& listPiece )
    {
        for ( const CoasterTrackPiece& piece : listPiece )
        {
            appendPiece( piece );
        }
    }

    CoasterTrack CoasterTrackBuilder::makeTrack( bool bCloseCircuit ) const
    {
        CoasterTrack track;
        for ( const CoasterTrack::Point& point : _listPoint )
        {
            track.appendPoint( point._position, point._up, point._flags );
        }

        const size_t pointCount = _listPoint.size();
        if ( bCloseCircuit && pointCount >= 3 )
        {
            // 끝에서 시작으로 가는 에르미트 연결이다. 끝과 시작의 접선을 그대로 이어 꺾임 없이 닫는다.
            const float3  endPosition   = _listPoint.back()._position;
            const float3  startPosition = _listPoint.front()._position;
            const float32 gap           = float3::getDistance( endPosition, startPosition );
            if ( gap > 0.5f )
            {
                const float3 endTangent   = ( endPosition - _listPoint[pointCount - 2]._position ).normalizedOr( computeForward(), MathUtil::kEpsilon );
                const float3 startTangent = ( _listPoint[1]._position - startPosition ).normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kEpsilon );
                // 끝이 시작점을 이미 지나 있으면(시작점이 끝의 뒤) 연결 곡선이 되접혀 날카롭게 꺾인다. 레이아웃이 틀렸다고 알린다.
                if ( ( startPosition - endPosition ).dot( endTangent ) < 0.0f )
                    SW_LOG_WARNING_ID( "CoasterTrack.CoasterLayoutEndsM", "Coaster layout ends %# m past its station - the closing connector folds back; end the layout behind the station", gap );
                const float32 tangentScale = gap * CoasterTrackInternal::kTangentScale;
                const uint32  segmentCount = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( gap * CoasterTrackInternal::kLengthEstimateScale / kSampleSpacing ) ) + 1u;
                for ( uint32 segmentIndex = 1; segmentIndex < segmentCount; ++segmentIndex )
                {
                    const float32 u        = static_cast<float32>( segmentIndex ) / static_cast<float32>( segmentCount );
                    const float32 u2       = u * u;
                    const float32 u3       = u2 * u;
                    const float32 h00      = 2.0f * u3 - CoasterTrackInternal::kHermiteSquareWeight * u2 + 1.0f;
                    const float32 h10      = u3 - 2.0f * u2 + u;
                    const float32 h01      = -2.0f * u3 + CoasterTrackInternal::kHermiteSquareWeight * u2;
                    const float32 h11      = u3 - u2;
                    const float3  position = endPosition * h00 + endTangent * ( h10 * tangentScale ) + startPosition * h01 + startTangent * ( h11 * tangentScale );
                    track.appendPoint( position, float3{ 0.0f, 1.0f, 0.0f }, CoasterSegmentFlag::kNone );
                }
            }
        }
        track.finalize( bCloseCircuit );
        return track;
    }

    float3 CoasterTrackBuilder::computeForward() const
    {
        return CoasterTrackInternal::getForwardOf( _heading );
    }

    void CoasterTrackBuilder::appendProfile( float32 length, float32 height, CoasterPieceKind type, uint8 flags )
    {
        const float32 horizontalLength = MathUtil::max( CoasterTrackInternal::kMinSectionLength, length );
        float32       rise             = 0.0f;
        if ( type == CoasterPieceKind::LiftHill )
            rise = MathUtil::abs( height );
        else if ( type == CoasterPieceKind::Drop )
            rise = -MathUtil::abs( height );
        const bool bHill = type == CoasterPieceKind::Hill;

        // 경사가 있으면 실제 곡선이 길다. 간격이 넓어지지 않게 높이만큼 점을 더 둔다.
        const float32 estimatedLength = horizontalLength + MathUtil::abs( height ) * CoasterTrackInternal::kLengthEstimateScale;
        const uint32  stepCount       = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( estimatedLength / kSampleSpacing ) );
        const float3  start           = _position;
        const float3  forward         = computeForward();
        for ( uint32 stepIndex = 1; stepIndex <= stepCount; ++stepIndex )
        {
            const float32 t     = static_cast<float32>( stepIndex ) / static_cast<float32>( stepCount );
            float32       y     = 0.0f;
            float32       slope = 0.0f; // dy / d(수평 거리)
            if ( bHill )
            {
                const float32 sine = MathUtil::sin( MathUtil::kPi * t );
                y                  = height * sine * sine;
                slope              = height * MathUtil::kPi * MathUtil::sin( 2.0f * MathUtil::kPi * t ) / horizontalLength;
            }
            else
            {
                y     = rise * MathUtil::smoothstep( 0.0f, 1.0f, t );
                slope = rise * CoasterTrackInternal::smoothStepSlope( t ) / horizontalLength;
            }
            const float3 position = start + forward * ( t * horizontalLength ) + float3{ 0.0f, y, 0.0f };
            appendPoint( position, forward + float3{ 0.0f, slope, 0.0f }, 0.0f, flags );
        }
        _position = start + forward * horizontalLength + float3{ 0.0f, bHill ? 0.0f : rise, 0.0f };
    }

    void CoasterTrackBuilder::appendTurn( const CoasterTrackPiece& piece, float32 directionSign )
    {
        const float32 radius       = MathUtil::max( 1.0f, piece._radius );
        const float32 totalAngle   = piece._angle.radians(); // 스키마가 0 보다 큰 각을 보장한다
        const float32 bank         = piece._bank.radians() * directionSign;
        const float32 rise         = piece._height;
        const float3  start        = _position;
        const float32 startHeading = _heading;
        const float3  center       = start + CoasterTrackInternal::getRightOf( startHeading ) * ( radius * directionSign );
        const uint32  stepCount    = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( ( radius * totalAngle + MathUtil::abs( rise ) ) / kSampleSpacing ) );

        for ( uint32 stepIndex = 1; stepIndex <= stepCount; ++stepIndex )
        {
            const float32 u       = static_cast<float32>( stepIndex ) / static_cast<float32>( stepCount );
            const float32 heading = startHeading + directionSign * totalAngle * u;
            const float3  flat    = center - CoasterTrackInternal::getRightOf( heading ) * ( radius * directionSign );
            const float32 y       = rise * MathUtil::smoothstep( 0.0f, 1.0f, u );
            // 접선(각도에 대한 미분)은 수평은 반지름 x 앞쪽이고, 수직은 높이 곡선의 기울기이다.
            const float3 tangent = CoasterTrackInternal::getForwardOf( heading ) * radius +
                                   float3{ 0.0f, rise * CoasterTrackInternal::smoothStepSlope( u ) / totalAngle, 0.0f };
            // 뱅크는 들어가며 기울고 나오며 바로 선다(앞뒤 20% 구간에서 부드럽게 변한다). 조각 경계에서 위쪽 벡터가 튀지 않게 하려는 것이다.
            const float32 edge       = MathUtil::min( u, 1.0f - u ) / CoasterTrackInternal::kBankEaseSpan;
            const float32 bankFactor = MathUtil::smoothstep( 0.0f, 1.0f, MathUtil::clamp( edge, 0.0f, 1.0f ) );
            appendPoint( flat + float3{ 0.0f, y, 0.0f }, tangent, bank * bankFactor, CoasterSegmentFlag::kNone );
        }
        _heading  = startHeading + directionSign * totalAngle;
        _position = center - CoasterTrackInternal::getRightOf( _heading ) * ( radius * directionSign ) + float3{ 0.0f, rise, 0.0f };
    }

    void CoasterTrackBuilder::appendLoop( const CoasterTrackPiece& piece )
    {
        // 클로소이드(물방울) 루프: 진행 각 φ 에서의 곡률 반지름이 아래는 크고(1.4R) 위는 작다(0.6R). 원형 루프는 위를 넘을 속도를 내려면 아래에서
        // G 가 너무 크다(실제 코스터가 원형을 쓰지 않는 이유이다). 높이는 2R 이고, 앞으로 π·0.4R 만큼 나아가 끝난다.
        const float32 radius       = MathUtil::max( 2.0f, piece._radius );
        const float32 bottomRadius = radius * CoasterTrackInternal::kLoopBottomRadiusScale;
        const float32 topRadius    = radius * CoasterTrackInternal::kLoopTopRadiusScale;
        const float32 width        = piece._width;
        const float3  start        = _position;
        const float3  forward      = computeForward();
        const float3  right        = CoasterTrackInternal::getRightOf( _heading );
        const float3  worldUp{ 0.0f, 1.0f, 0.0f };
        const float32 fullTurn  = 2.0f * MathUtil::kPi;
        const uint32  stepCount = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( fullTurn * radius * CoasterTrackInternal::kLoopArcMargin / kSampleSpacing ) ) * 2u; // 적분 간격이다. 점은 이보다 성기게 둔다
        const float32 stepAngle = fullTurn / static_cast<float32>( stepCount );

        float32 along  = 0.0f; // 앞으로 간 거리
        float32 height = 0.0f;
        for ( uint32 stepIndex = 1; stepIndex <= stepCount; ++stepIndex )
        {
            // 중점 규칙으로 적분한다. 이 구간 가운데 각에서의 반지름 x 각이 호 길이이다.
            const float32 middleAngle = ( static_cast<float32>( stepIndex ) - 0.5f ) * stepAngle;
            const float32 curveRadius = topRadius + ( bottomRadius - topRadius ) * ( MathUtil::cos( middleAngle ) + 1.0f ) * 0.5f;
            along += curveRadius * stepAngle * MathUtil::cos( middleAngle );
            height += curveRadius * stepAngle * MathUtil::sin( middleAngle );
            if ( ( stepIndex % 2u ) != 0u && stepIndex != stepCount )
                continue;

            const float32 angle    = static_cast<float32>( stepIndex ) * stepAngle;
            const float32 progress = angle / fullTurn;
            const float3  position = start + forward * along + worldUp * height + right * ( width * MathUtil::smoothstep( 0.0f, 1.0f, progress ) );
            // 탑승자의 위쪽은 곡률 중심 쪽이므로 꼭대기에서는 아래를 향한다(뒤집힘).
            CoasterTrack::Point point;
            point._position = position;
            point._up       = forward * ( -MathUtil::sin( angle ) ) + worldUp * MathUtil::cos( angle );
            point._flags    = CoasterSegmentFlag::kNone;
            _listPoint.push_back( point );
        }
        _position = start + forward * along + right * width;
    }

    void CoasterTrackBuilder::appendPoint( const float3& position, const float3& tangent, float32 bank, uint8 flags )
    {
        const float3 worldUp{ 0.0f, 1.0f, 0.0f };
        const float3 unitTangent = tangent.normalizedOr( computeForward(), MathUtil::kEpsilon );
        float3       up          = CoasterTrackInternal::orthogonalize( worldUp, unitTangent, worldUp );
        if ( bank != 0.0f )
        {
            const float3 right = up.cross( unitTangent );
            up                 = up * MathUtil::cos( bank ) + right * MathUtil::sin( bank );
        }

        CoasterTrack::Point point;
        point._position = position;
        point._up       = up;
        point._flags    = flags;
        _listPoint.push_back( point );
    }

    // ------------------------------------------------------------------------------
    // CoasterLayoutDef
    // ------------------------------------------------------------------------------
    CoasterTrack CoasterLayoutDef::makeTrack( const float3& stationPosition, float32 headingDegrees ) const
    {
        CoasterTrackBuilder builder;
        builder.reset( stationPosition + float3{ 0.0f, _startHeight, 0.0f }, headingDegrees );
        builder.appendPieces( _listPiece );
        return builder.makeTrack( true );
    }

    // ------------------------------------------------------------------------------
    // CoasterLayoutCatalog
    // ------------------------------------------------------------------------------
    CoasterLayoutCatalog::CoasterLayoutCatalog()
        : _physics{}
        , _physicsCount{ 0 }
        , _ratingCount{ 0 }
    {
    }

    XMLElementReadResult CoasterLayoutCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<CoasterLayoutCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CoasterLayoutCatalog::loadPhysics>( "Physics" ),
            Element::of<&CoasterLayoutCatalog::loadRating>( "Rating" ),
            Element::of<&CoasterLayoutCatalog::loadLayout>( "Layout" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 열차 물리 · 평가 계수는 데이터에만 있다 — 한 번도 읽지 못한 카탈로그는 로드 실패다(열차가 C++ 기본값으로 열리지 않는다, 감사 K-4).
        if ( _physicsCount == 0 || _ratingCount == 0 )
        {
            context.addError( "CoasterLayoutCatalog.PhysicsMissing", "<CoasterLayoutCatalog> needs one <Physics .../> and one <Rating .../> line (every coaster rule value is data)" );
            return XMLElementReadResult::makeFailed();
        }
        return result;
    }

    bool CoasterLayoutCatalog::loadPhysics( const XMLNode& node, ValidationContext& context )
    {
        auto [physics, bPhysicsRead] = XMLFields::readProperties<CoasterPhysicsParams>( node, context );
        if ( bPhysicsRead == false )
        {
            context.addError( "CoasterLayoutCatalog.PhysicsInvalid", "<Physics> has missing or out-of-range values" );
            return false;
        }
        physics._ratingWeights = _physics._ratingWeights; // 평가 계수는 `<Rating>` 줄이 따로 정한다
        _physics               = physics;                 // 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다 — 칸 일부만 두지 않는다
        ++_physicsCount;
        return true;
    }

    bool CoasterLayoutCatalog::loadRating( const XMLNode& node, ValidationContext& context )
    {
        auto [weights, bWeightsRead] = XMLFields::readProperties<CoasterRatingWeights>( node, context );
        if ( bWeightsRead == false )
        {
            context.addError( "CoasterLayoutCatalog.RatingInvalid", "<Rating> has missing or out-of-range values" );
            return false;
        }
        _physics._ratingWeights = weights;
        ++_ratingCount;
        return true;
    }

    bool CoasterLayoutCatalog::loadLayout( const XMLNode& node, ValidationContext& context )
    {
        auto [layout, bValid] = XMLFields::readProperties<CoasterLayoutDef>( node, context );
        bValid                = GameDataXML::readChildrenInto( node, "Piece", context, layout._listPiece ) && bValid;
        if ( layout._listPiece.empty() )
        {
            context.addError( "CoasterTrack.LayoutNoPieces", "layout '%#' has no pieces", layout._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( layout, context, *this );
    }
} // namespace sw
