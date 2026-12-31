#include "pch.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"

namespace sw
{
    namespace
    {
        struct DebugDrawQueueSubsystemInternal
        {
            /** @brief 이보다 짧은 축 · 선은 0 으로 봅니다. */
            static constexpr float32 kDegenerateLength = MathUtil::kEpsilon;

            /** @brief 구를 그리는 단위 원의 꼭짓점입니다(`kSphereCircleSegmentCount` 칸 + 닫는 점). 한 번 풀어 모든 구 · 축이 같이 읽는다. */
            struct UnitCircle
            {
                float32 _arrCos[DebugDrawQueueSubsystem::kSphereCircleSegmentCount + 1];
                float32 _arrSin[DebugDrawQueueSubsystem::kSphereCircleSegmentCount + 1];
            };

            static UnitCircle makeUnitCircle()
            {
                constexpr float32 kStep = ( MathUtil::kPi * 2.0f ) / static_cast<float32>( DebugDrawQueueSubsystem::kSphereCircleSegmentCount );
                UnitCircle        circle{};
                for ( uint32 index = 0; index <= DebugDrawQueueSubsystem::kSphereCircleSegmentCount; ++index )
                {
                    circle._arrCos[index] = MathUtil::cos( kStep * static_cast<float32>( index ) );
                    circle._arrSin[index] = MathUtil::sin( kStep * static_cast<float32>( index ) );
                }
                return circle;
            }

            /**
             * @brief 멈춘 프레임(델타 0)에 한 프레임짜리(남은 시간 0)를 새로 넣은 카테고리는, 앞 프레임에서 남겨 둔 그 카테고리의 한 프레임짜리를 뺍니다.
             * @details 멈춘 동안에도 도는 그리기(디버그 HUD 섹션)가 프레임마다 다시 넣으면 남겨 둔 것과 쌓여 큐가 끝없이 자랐다. 멈춘 그리기(씬 틱)의 카테고리는 새로 넣지 않으니
             *          마지막 프레임의 도형이 그대로 남는다. @p carriedCount 는 앞 `endFrame` 이 남긴 항목 수다(그 뒤가 이번 프레임에 넣은 것).
             */
            template <typename T>
            static void dropRefreshedOneFrameItems( vector<T>& inoutList, size_t carriedCount )
            {
                unordered_set<hashed_string> uniqueRefreshed;
                for ( size_t index = carriedCount; index < inoutList.size(); ++index )
                {
                    if ( inoutList[index]._lifetime.isActive() == false )
                        uniqueRefreshed.insert( inoutList[index]._category );
                }
                if ( uniqueRefreshed.empty() )
                    return;
                size_t keepCount = 0;
                for ( size_t index = 0; index < inoutList.size(); ++index )
                {
                    T&         item        = inoutList[index];
                    const bool bSuperseded = index < carriedCount && item._lifetime.isActive() == false && uniqueRefreshed.count( item._category ) != 0;
                    if ( bSuperseded )
                        continue;
                    if ( keepCount != index )
                        inoutList[keepCount] = std::move( item );
                    ++keepCount;
                }
                inoutList.resize( keepCount );
            }

            /**
             * @brief 도형 한 종류의 프레임을 맺습니다. 멈춘 프레임이면 다시 넣은 한 프레임짜리를 바꿔 끼고, 켜진 카테고리만 보이는 목록에 담고, 시간을 흘려 끝난 것을 빼고 남은 수를 적습니다.
             * @details 선 · 구 · 글자가 같은 차례를 따른다. 지속 시간 0 인 것도 한 번 보이므로 끝난 스텝이 아니라 끝난 상태를 본다. 델타가 0 이면(일시정지) 아무것도 빼지 않아
             *          멈춘 화면에서 마지막 프레임의 도형을 그대로 본다. 보이는 목록은 그리는 쪽이 잠금 없이 읽는 사본이라 남는 것은 복사하되, 이번에 빠지는 것(글자 포함)은 옮긴다.
             *          @p uniqueDisabled 는 잠금 안에서 읽은 꺼진 카테고리다(`isCategoryEnabledLocked` 와 같은 판정).
             */
            template <typename T>
            static void endTypeFrame( vector<T>& inoutList, vector<T>& outListVisible, size_t& inoutCarriedCount, GameSeconds deltaTime, const unordered_set<hashed_string>& uniqueDisabled )
            {
                const bool bPaused = deltaTime <= GameSeconds{};
                if ( bPaused )
                    dropRefreshedOneFrameItems( inoutList, inoutCarriedCount );
                outListVisible.clear();
                outListVisible.reserve( inoutList.size() );
                size_t keepCount = 0;
                for ( size_t index = 0; index < inoutList.size(); ++index )
                {
                    T& item = inoutList[index];
                    if ( bPaused == false )
                        (void)item._lifetime.update( deltaTime );
                    const bool bAlive   = bPaused || item._lifetime.isActive();
                    const bool bVisible = ContainerUtil::contains( uniqueDisabled, item._category ) == false;
                    if ( bAlive == false )
                    {
                        if ( bVisible )
                            outListVisible.push_back( std::move( item ) );
                        continue;
                    }
                    if ( bVisible )
                        outListVisible.push_back( item );
                    if ( keepCount != index )
                        inoutList[keepCount] = std::move( item );
                    ++keepCount;
                }
                inoutList.resize( keepCount );
                inoutCarriedCount = inoutList.size();
            }

            static void setMember( unordered_set<hashed_string>& inoutUniqueSet, const hashed_string& category, bool bMember )
            {
                if ( bMember )
                    inoutUniqueSet.insert( category );
                else
                    inoutUniqueSet.erase( category );
            }

            static void shiftItem( DebugLine& line, const float3& delta )
            {
                line._from = line._from + delta;
                line._to   = line._to + delta;
            }
            static void shiftItem( DebugSphere& sphere, const float3& delta ) { sphere._center = sphere._center + delta; }
            static void shiftItem( DebugDrawQueueSubsystem::Text& text, const float3& delta ) { text._position = text._position + delta; }

            /** @brief 남은 목록과 보이는 목록의 자리를 함께 옮깁니다(월드 원점 이동). */
            template <typename T>
            static void shiftType( vector<T>& inoutList, vector<T>& inoutListVisible, const float3& delta )
            {
                for ( T& item : inoutList )
                {
                    shiftItem( item, delta );
                }
                for ( T& item : inoutListVisible )
                {
                    shiftItem( item, delta );
                }
            }
        };
    } // namespace

    DebugDrawQueueSubsystem::DebugDrawQueueSubsystem()
        : _mutex{}
        , _listLine{}
        , _listSphere{}
        , _listText{}
        , _listScreenMessage{}
        , _listVisibleLine{}
        , _listVisibleSphere{}
        , _listVisibleText{}
        , _listVisibleScreenMessage{}
        , _uniqueCategory{}
        , _defaultCategory{ kDefaultCategoryName }
        , _screenMessageCategory{ kScreenMessageCategoryName }
        , _carriedLineCount{ 0 }
        , _carriedSphereCount{ 0 }
        , _carriedTextCount{ 0 }
        , _carriedScreenMessageCount{ 0 }
    {
    }

    void DebugDrawQueueSubsystem::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listLine.clear();
        _listSphere.clear();
        _listText.clear();
        _listScreenMessage.clear();
        _listVisibleLine.clear();
        _listVisibleSphere.clear();
        _listVisibleText.clear();
        _listVisibleScreenMessage.clear();
        _carriedLineCount          = 0;
        _carriedSphereCount        = 0;
        _carriedTextCount          = 0;
        _carriedScreenMessageCount = 0;
    }

    void DebugDrawQueueSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            clear(); // 카테고리 켜짐은 도구 설정이라 남는다
    }

    const utf8* DebugDrawQueueSubsystem::findGameInstanceStateName() const
    {
        scoped_lock<mutex> lock{ _mutex };
        const bool         bNoShape = _listLine.empty() && _listSphere.empty() && _listText.empty();
        return bNoShape && _listScreenMessage.empty() ? nullptr : "debug shapes";
    }

    void DebugDrawQueueSubsystem::endFrame( GameSeconds deltaTime )
    {
        using Internal = DebugDrawQueueSubsystemInternal;
        scoped_lock<mutex>                  lock{ _mutex };
        const unordered_set<hashed_string>& uniqueDisabled = _uniqueDisabledCategory.get();
        Internal::endTypeFrame( _listLine, _listVisibleLine, _carriedLineCount, deltaTime, uniqueDisabled );
        Internal::endTypeFrame( _listSphere, _listVisibleSphere, _carriedSphereCount, deltaTime, uniqueDisabled );
        Internal::endTypeFrame( _listText, _listVisibleText, _carriedTextCount, deltaTime, uniqueDisabled );
        Internal::endTypeFrame( _listScreenMessage, _listVisibleScreenMessage, _carriedScreenMessageCount, deltaTime, uniqueDisabled );
    }

    void DebugDrawQueueSubsystem::drawLine( const WorldOrigin& origin, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawLocalLine( origin.toLocal( from ), origin.toLocal( to ), color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawSphere( const WorldOrigin& origin, const AbsolutePosition& center, float32 radius, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawSphere( origin.toLocal( center ), radius, color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawBox( const WorldOrigin& origin, const AbsolutePosition& center, const float3& halfExtent, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawBox( origin.toLocal( center ), halfExtent, color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawOrientedBox( const WorldOrigin& origin, const AbsolutePosition& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds,
                                                   const hashed_string& category )
    {
        drawLocalOrientedBox( origin.toLocal( center ), halfExtent, rotation, color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawArrow( const WorldOrigin& origin, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawArrow( origin.toLocal( from ), origin.toLocal( to ), color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawText( const WorldOrigin& origin, const AbsolutePosition& position, string_view text, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawText( origin.toLocal( position ), text, color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::applyWorldOffset( const float3& delta )
    {
        using Internal = DebugDrawQueueSubsystemInternal;
        scoped_lock<mutex> lock{ _mutex };
        Internal::shiftType( _listLine, _listVisibleLine, delta );
        Internal::shiftType( _listSphere, _listVisibleSphere, delta );
        Internal::shiftType( _listText, _listVisibleText, delta );
    }

    void DebugDrawQueueSubsystem::drawLocalLine( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        scoped_lock<mutex> lock{ _mutex };
        addLineLocked( from, to, color, durationSeconds, registerCategoryLocked( category ) );
    }

    void DebugDrawQueueSubsystem::drawSphere( const float3& center, float32 radius, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        scoped_lock<mutex> lock{ _mutex };
        DebugSphere        sphere{};
        sphere._center   = center;
        sphere._radius   = radius;
        sphere._color    = color;
        sphere._category = registerCategoryLocked( category );
        sphere._lifetime.start( durationSeconds );
        _listSphere.push_back( sphere );
    }

    void DebugDrawQueueSubsystem::drawBox( const float3& center, const float3& halfExtent, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        drawLocalOrientedBox( center, halfExtent, quaternion::Identity, color, durationSeconds, category );
    }

    void DebugDrawQueueSubsystem::drawLocalOrientedBox( const float3& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds,
                                                        const hashed_string& category )
    {
        const float3 axisX = float3::transform( float3{ halfExtent._x, 0.0f, 0.0f }, rotation );
        const float3 axisY = float3::transform( float3{ 0.0f, halfExtent._y, 0.0f }, rotation );
        const float3 axisZ = float3::transform( float3{ 0.0f, 0.0f, halfExtent._z }, rotation );

        scoped_lock<mutex>  lock{ _mutex };
        const hashed_string resolvedCategory = registerCategoryLocked( category );

        // 반 크기가 0 인 축이 있으면 사각형 하나다(2D). 위 · 아래 면이 겹치고 세로 모서리는 길이가 0 이라 선 넷만 남긴다.
        const float3  arrAxis[]  = { axisX, axisY, axisZ };
        const float32 arrHalf[]  = { halfExtent._x, halfExtent._y, halfExtent._z };
        float3        arrEdge[3] = {};
        uint32        edgeCount  = 0;
        for ( uint32 axisIndex = 0; axisIndex < 3; ++axisIndex )
        {
            if ( MathUtil::abs( arrHalf[axisIndex] ) > DebugDrawQueueSubsystemInternal::kDegenerateLength )
                arrEdge[edgeCount++] = arrAxis[axisIndex];
        }
        if ( edgeCount < 3 )
        {
            const float3 arrCorner[] = { center - arrEdge[0] - arrEdge[1], center + arrEdge[0] - arrEdge[1], center + arrEdge[0] + arrEdge[1],
                                         center - arrEdge[0] + arrEdge[1] };
            for ( uint32 cornerIndex = 0; cornerIndex < 4; ++cornerIndex )
            {
                addLineLocked( arrCorner[cornerIndex], arrCorner[( cornerIndex + 1 ) % 4], color, durationSeconds, resolvedCategory );
            }
            return;
        }

        // 꼭짓점 번호의 비트 0 · 1 · 2 가 X · Y · Z 의 +/- 다. 모서리는 비트 하나만 다른 두 꼭짓점이다.
        float3 arrCorner[8];
        for ( uint32 cornerIndex = 0; cornerIndex < 8; ++cornerIndex )
        {
            const float32 signX    = ( cornerIndex & 1u ) != 0 ? 1.0f : -1.0f;
            const float32 signY    = ( cornerIndex & 2u ) != 0 ? 1.0f : -1.0f;
            const float32 signZ    = ( cornerIndex & 4u ) != 0 ? 1.0f : -1.0f;
            arrCorner[cornerIndex] = center + axisX * signX + axisY * signY + axisZ * signZ;
        }
        for ( uint32 cornerIndex = 0; cornerIndex < 8; ++cornerIndex )
        {
            for ( uint32 bit = 1; bit < 8; bit <<= 1 )
            {
                const uint32 otherIndex = cornerIndex | bit;
                if ( otherIndex != cornerIndex )
                    addLineLocked( arrCorner[cornerIndex], arrCorner[otherIndex], color, durationSeconds, resolvedCategory );
            }
        }
    }

    void DebugDrawQueueSubsystem::drawArrow( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        const float3  shaft  = to - from;
        const float32 length = shaft.getLength();
        if ( length <= DebugDrawQueueSubsystemInternal::kDegenerateLength )
            return;
        const float3 direction = shaft * ( 1.0f / length );

        // 머리 한 쌍은 XY 평면 안의 수직(2D 뷰에서 보이는 화살촉), 다른 한 쌍은 그 둘에 수직이다.
        const float32 planarLength = MathUtil::sqrt( direction._x * direction._x + direction._y * direction._y );
        const float3  sideA        = planarLength > DebugDrawQueueSubsystemInternal::kDegenerateLength ? float3{ -direction._y / planarLength, direction._x / planarLength, 0.0f }
                                                                                                       : float3{ 1.0f, 0.0f, 0.0f };
        const float3  sideB        = direction.cross( sideA ).normalized();
        const float32 headLength   = length * kArrowHeadRatio;
        const float32 headWidth    = headLength * 0.5f;
        const float3  headBase     = to - direction * headLength;

        scoped_lock<mutex>  lock{ _mutex };
        const hashed_string resolvedCategory = registerCategoryLocked( category );
        addLineLocked( from, to, color, durationSeconds, resolvedCategory );
        addLineLocked( to, headBase + sideA * headWidth, color, durationSeconds, resolvedCategory );
        addLineLocked( to, headBase - sideA * headWidth, color, durationSeconds, resolvedCategory );
        addLineLocked( to, headBase + sideB * headWidth, color, durationSeconds, resolvedCategory );
        addLineLocked( to, headBase - sideB * headWidth, color, durationSeconds, resolvedCategory );
    }

    void DebugDrawQueueSubsystem::drawText( const float3& position, string_view text, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        Text item{};
        item._position = position;
        item._color    = color;
        item._text     = string( text ); // 병렬 onTick 이 모두 지나는 잠금 밖에서 복사한다
        scoped_lock<mutex> lock{ _mutex };
        item._category = registerCategoryLocked( category );
        item._lifetime.start( durationSeconds );
        _listText.push_back( std::move( item ) );
    }

    void DebugDrawQueueSubsystem::showScreenMessage( const hashed_string& key, string_view text, const float4& color, Duration durationSeconds )
    {
        ScreenMessage message{};
        message._key   = key;
        message._color = color;
        message._text  = string( text ); // 잠금 밖에서 복사한다(`drawText` 와 같다)
        message._lifetime.start( durationSeconds );
        scoped_lock<mutex> lock{ _mutex };
        message._category = registerCategoryLocked( _screenMessageCategory );
        if ( key.empty() == false )
        {
            // 제자리에서 바꾼다 — 갱신 빈도가 다른 줄끼리 자리를 바꾸며 깜박이지 않게.
            // shortcut: 멈춘 동안 키 없는 한 프레임짜리와 섞으면 키 있는 한 프레임짜리가 한 프레임씩 빠진다. 멈춘 화면에서 둘을 섞어 쓰는 곳이 생기면 다시 띄운 줄을 `dropRefreshedOneFrameItems` 가 알게 한다.
            for ( ScreenMessage& shown : _listScreenMessage )
            {
                if ( shown._key != key )
                    continue;
                shown = std::move( message );
                return;
            }
        }
        _listScreenMessage.push_back( std::move( message ) );
    }

    void DebugDrawQueueSubsystem::setCategoryEnabled( const hashed_string& category, bool bEnabled )
    {
        scoped_lock<mutex>  lock{ _mutex };
        const hashed_string resolved = registerCategoryLocked( category );
        _uniqueDisabledCategory.edit(
            [&]( unordered_set<hashed_string>& inoutUniqueSet )
        { DebugDrawQueueSubsystemInternal::setMember( inoutUniqueSet, resolved, bEnabled == false ); } );
    }

    void DebugDrawQueueSubsystem::setCategoryOccluded( const hashed_string& category, bool bOccluded )
    {
        scoped_lock<mutex>  lock{ _mutex };
        const hashed_string resolved = registerCategoryLocked( category );
        _uniqueOccludedCategory.edit(
            [&]( unordered_set<hashed_string>& inoutUniqueSet )
        { DebugDrawQueueSubsystemInternal::setMember( inoutUniqueSet, resolved, bOccluded ); } );
    }

    unordered_set<hashed_string> DebugDrawQueueSubsystem::getOccludedCategories() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _uniqueOccludedCategory.get();
    }

    bool DebugDrawQueueSubsystem::isCategoryEnabled( const hashed_string& category ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return isCategoryEnabledLocked( category.empty() ? _defaultCategory : category );
    }

    void DebugDrawQueueSubsystem::collectCategories( vector<hashed_string>& outListCategory ) const
    {
        outListCategory.clear();
        {
            scoped_lock<mutex> lock{ _mutex };
            outListCategory.reserve( _uniqueCategory.size() );
            for ( const hashed_string& category : _uniqueCategory )
            {
                outListCategory.push_back( category );
            }
        }
        VectorUtil::sort( outListCategory, HashedStringLexicalLess{} );
    }

    void DebugDrawQueueSubsystem::appendVisibleSegments( ViewDimension dimension, vector<DebugLine>& outListLine ) const
    {
        outListLine.insert( outListLine.end(), _listVisibleLine.begin(), _listVisibleLine.end() );

        // 구는 축마다 대원 하나씩 — 어느 방향에서 봐도 윤곽이 보인다. 2D 뷰는 XY 원 하나다.
        if ( _listVisibleSphere.empty() )
            return;
        const DebugDrawQueueSubsystemInternal::UnitCircle circle      = DebugDrawQueueSubsystemInternal::makeUnitCircle(); // 부를 때 한 번(구 · 축 · 선분마다가 아니다)
        const uint32                                      circleCount = dimension == ViewDimension::Flat2D ? 1u : 3u;
        outListLine.reserve( outListLine.size() + _listVisibleSphere.size() * circleCount * kSphereCircleSegmentCount );
        // 대원마다 (cos 축, sin 축) — XY · XZ · YZ 평면. 2D 뷰는 첫 줄만 쓴다.
        const float3 arrBasis[3][2] = {
            {float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }},
            {float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }},
            {float3{ 0.0f, 1.0f, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }},
        };
        for ( const DebugSphere& sphere : _listVisibleSphere )
        {
            for ( uint32 axisIndex = 0; axisIndex < circleCount; ++axisIndex )
            {
                const float3 axisCos = arrBasis[axisIndex][0] * sphere._radius;
                const float3 axisSin = arrBasis[axisIndex][1] * sphere._radius;
                for ( uint32 segmentIndex = 0; segmentIndex < kSphereCircleSegmentCount; ++segmentIndex )
                {
                    const float3 offsetA = axisCos * circle._arrCos[segmentIndex] + axisSin * circle._arrSin[segmentIndex];
                    const float3 offsetB = axisCos * circle._arrCos[segmentIndex + 1] + axisSin * circle._arrSin[segmentIndex + 1];
                    DebugLine&   line    = outListLine.emplace_back();
                    line._from           = sphere._center + offsetA;
                    line._to             = sphere._center + offsetB;
                    line._color          = sphere._color;
                    line._category       = sphere._category;
                }
            }
        }
    }

    hashed_string DebugDrawQueueSubsystem::registerCategoryLocked( const hashed_string& category )
    {
        const hashed_string& resolved = category.empty() ? _defaultCategory : category;
        _uniqueCategory.insert( resolved ); // 이미 있으면 아무 일도 하지 않는다(그리기 호출마다 찾기 둘을 치르지 않는다)
        return resolved;
    }

    void DebugDrawQueueSubsystem::addLineLocked( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category )
    {
        if ( ( to - from ).getLength() <= DebugDrawQueueSubsystemInternal::kDegenerateLength )
            return;
        DebugLine line{};
        line._from     = from;
        line._to       = to;
        line._color    = color;
        line._category = category;
        line._lifetime.start( durationSeconds );
        _listLine.push_back( line );
    }

    bool DebugDrawQueueSubsystem::isCategoryEnabledLocked( const hashed_string& category ) const
    {
        const unordered_set<hashed_string>& uniqueDisabled = _uniqueDisabledCategory.get();
        return ContainerUtil::contains( uniqueDisabled, category ) == false;
    }

    // 큐는 개발 도구가 들고, 엔진 창구 칸(`IDebugDrawQueue` — 정의는 Engine.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM( DebugDrawQueueSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        DebugDrawQueueSubsystem&    queue    = scope.emplaceSubsystem<DebugDrawQueueSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IDebugDrawQueue>( queue, queue.getEngineDebugDrawQueue() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
