#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/PropertyShapeValue.h"

#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"

namespace sw::editor
{
    namespace
    {
        struct PropertyShapeValueInternal
        {
            /** @brief 화살표 방향이 틀 Y 와 나란하다고 보는 문턱(1 - |cos|)입니다. */
            static constexpr float32 kParallelLimit = MathUtil::kEpsilon;
            /** @brief 화살촉 폭 ÷ 화살촉 길이입니다. */
            static constexpr float32 kArrowHeadWidthRatio = 0.4f;
            /** @brief 캡슐 끝 반원 하나를 긋는 선분 수입니다. */
            static constexpr uint32 kArcSegmentCount = PropertyShapeValue::kCircleSegmentCount / 2;
            /** @brief 바닥 원점 캡슐의 높이 손잡이 거리 ÷ (반 높이 + 반지름)입니다 — 바닥에서 꼭대기까지. */
            static constexpr float32 kBaseHeightSpan = 2.0f;

            /** @brief 틀의 두 축 @p axisA · @p axisB 가 놓는 평면에 중심 @p center, 반지름 @p radius 의 원을 긋습니다. */
            static void addCircle( const float3& center, const float3& axisA, const float3& axisB, float32 radius, const EditorVisualizerLine& prototype,
                                   EditorVisualizerDrawList& outDrawList )
            {
                float3 arrPoint[PropertyShapeValue::kCircleSegmentCount];
                for ( uint32 index = 0; index < PropertyShapeValue::kCircleSegmentCount; ++index )
                {
                    const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( PropertyShapeValue::kCircleSegmentCount );
                    arrPoint[index]     = center + axisA * ( MathUtil::cos( angle ) * radius ) + axisB * ( MathUtil::sin( angle ) * radius );
                }
                outDrawList.addLoop( arrPoint, PropertyShapeValue::kCircleSegmentCount, prototype );
            }

            /** @brief @p axisA 에서 @p axisB 쪽을 지나 -@p axisA 까지의 반원(열린 꺾은선)을 긋습니다. */
            static void addHalfCircle( const float3& center, const float3& axisA, const float3& axisB, float32 radius, const EditorVisualizerLine& prototype,
                                       EditorVisualizerDrawList& outDrawList )
            {
                float3 previous = center + axisA * radius;
                for ( uint32 index = 1; index <= kArcSegmentCount; ++index )
                {
                    const float32 angle   = MathUtil::kPi * static_cast<float32>( index ) / static_cast<float32>( kArcSegmentCount );
                    const float3  current = center + axisA * ( MathUtil::cos( angle ) * radius ) + axisB * ( MathUtil::sin( angle ) * radius );
                    addSegment( previous, current, prototype, outDrawList );
                    previous = current;
                }
            }

            static void addSegment( const float3& from, const float3& to, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                EditorVisualizerLine line = prototype;
                line._from                = from;
                line._to                  = to;
                outDrawList.addLine( line );
            }

            /** @brief 원뿔 반각을 그릴 · 끌 수 있는 범위로 자릅니다. */
            static float32 clampConeAngle( float32 angle ) { return MathUtil::clamp( angle, 0.0f, PropertyShapeValue::kMaxConeAngle ); }

            /** @brief 손잡이 하나를 만듭니다(틀 · 대상 · 종류 · 축 · 부호 · 축 시작점 · 방향 · 거리). */
            static PropertyShapeHandle makeHandle( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, PropertyShapeHandleType type, uint32 axis,
                                                   float32 sign, const float3& center, const float3& direction, float32 distance )
            {
                PropertyShapeHandle handle{};
                handle._frame       = value._frame;
                handle._vector      = value._vector;
                handle._number      = value.getWorldNumber();
                handle._range       = value.getWorldRange();
                handle._numberScale = value._numberScale;
                handle._rangeScale  = value._rangeScale;
                handle._vectorScale = value._vectorScale;
                handle._componentID = componentID;
                handle._property    = property;
                handle._type        = type;
                handle._axis        = axis;
                handle._sign        = sign;
                handle._center      = center;
                handle._direction   = direction;
                handle._position    = center + direction * distance;
                handle._bPlanar     = value._bPlanar;
                return handle;
            }

            /** @brief 레이가 틀의 XZ 평면(원점을 지난다)과 만난 자리의 로컬 좌표입니다. 만나지 않으면 없음입니다. */
            static optional<float3> findGroundHit( const PropertyShapeFrame& frame, const Ray& ray )
            {
                float32 distance = 0.0f;
                if ( Ray::intersectPlane( ray, frame._origin, frame._axisY, MathUtil::kMaxFloat, distance ) == false )
                    return nullopt;
                return frame.toLocalVector( ray.getPoint( distance ) - frame._origin );
            }

            /** @brief 자리 @p position 에 틀 축을 따르는 십자를 긋습니다. */
            static void addMarker( const PropertyShapeFrame& frame, const float3& position, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                for ( uint32 axis = 0; axis < 3; ++axis )
                {
                    const float3 arm = frame.getAxis( axis ) * PropertyShapeValue::kMarkerHalfSize;
                    addSegment( position - arm, position + arm, prototype, outDrawList );
                }
            }

            /** @brief 부채꼴 가운데(로컬 +Z)에서 @p angle 만큼 +X 쪽으로 돈 월드 방향입니다. */
            static float3 computeSectorDirection( const PropertyShapeFrame& frame, float32 angle ) { return frame._axisZ * MathUtil::cos( angle ) + frame._axisX * MathUtil::sin( angle ); }

            /** @brief 부채꼴이 그릴 반각(0 ~ π)입니다. */
            static float32 clampSectorAngle( float32 angle ) { return MathUtil::clamp( angle, 0.0f, MathUtil::kPi ); }

            /** @brief 수평 방향(+X 에서 +Z 쪽)의 월드 단위 벡터입니다. */
            static float3 computeHeadingDirection( const PropertyShapeValue& value ) { return value._frame._axisX * MathUtil::cos( value._number ) + value._frame._axisZ * MathUtil::sin( value._number ); }

            /** @brief 중심 @p center 에서 틀 축 @p axis 의 양 · 음 쪽으로 거리 @p distance 의 손잡이 둘을 붙입니다. */
            static void addAxisPair( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, PropertyShapeHandleType type, uint32 axis,
                                     const float3& center, float32 distance, vector<PropertyShapeHandle>& outListHandle )
            {
                for ( const float32 sign : { 1.0f, -1.0f } )
                {
                    outListHandle.push_back( makeHandle( value, componentID, property, type, axis, sign, center, value._frame.getAxis( axis ) * sign, distance ) );
                }
            }

            static void addSphereLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                addSphere( value, value.getWorldNumber(), prototype, outDrawList );
            }

            /** @brief 최소(소리가 온 크기인 곳) · 최대(곡선 끝) 거리의 구입니다. 감쇠가 없는 이벤트(2D · 빈 이름)는 최대가 0 이라 긋지 않는다. */
            static void addSoundRangeLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                if ( value._range <= 0.0f )
                    return;
                addSphere( value, value._number, prototype, outDrawList );
                addSphere( value, value._range, prototype, outDrawList );
            }

            /** @brief 틀 원점 둘레로 반지름 @p number 의 세 원을 긋습니다. */
            static void addSphere( const PropertyShapeValue& value, float32 number, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float3& origin = value._frame._origin;
                const float3& axisX  = value._frame._axisX;
                const float3& axisY  = value._frame._axisY;
                const float3& axisZ  = value._frame._axisZ;
                // 축 배율(`_axisScale`)이 다르면 타원체다 — 세 원이 각 평면의 타원이 된다.
                const float3 scaledX = axisX * value._axisScale._x;
                const float3 scaledY = axisY * value._axisScale._y;
                const float3 scaledZ = axisZ * value._axisScale._z;
                addCircle( origin, scaledX, scaledY, number, prototype, outDrawList );
                addCircle( origin, scaledY, scaledZ, number, prototype, outDrawList );
                addCircle( origin, scaledZ, scaledX, number, prototype, outDrawList );
            }

            static void addBoxLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float3  extent = value.getWorldVector();
                const float3& origin = value._frame._origin;
                if ( value._bPlanar != 0 )
                {
                    // 평면 상자(2D 셰이프 반 크기 float2)는 로컬 XY 사각형 하나다 — 12 모서리로 그리면 같은 선이 겹친다.
                    const float3 arrRect[4] = { origin + value._frame.toWorldVector( float3{ -extent._x, -extent._y, 0.0f } ), origin + value._frame.toWorldVector( float3{ extent._x, -extent._y, 0.0f } ),
                                                origin + value._frame.toWorldVector( float3{ extent._x, extent._y, 0.0f } ), origin + value._frame.toWorldVector( float3{ -extent._x, extent._y, 0.0f } ) };
                    outDrawList.addLoop( arrRect, 4, prototype );
                    return;
                }
                float3 arrCorner[8];
                for ( uint32 index = 0; index < 8; ++index )
                {
                    const float32 sx = ( index & 1u ) != 0 ? 1.0f : -1.0f;
                    const float32 sy = ( index & 2u ) != 0 ? 1.0f : -1.0f;
                    const float32 sz = ( index & 4u ) != 0 ? 1.0f : -1.0f;
                    arrCorner[index] = origin + value._frame.toWorldVector( float3{ sx * extent._x, sy * extent._y, sz * extent._z } );
                }
                // 모서리는 한 비트만 다른 꼭짓점 쌍이다(꼭짓점 8 × 축 3 ÷ 2 = 12).
                for ( uint32 index = 0; index < 8; ++index )
                {
                    for ( uint32 bit = 1; bit < 8; bit <<= 1 )
                    {
                        if ( ( index & bit ) == 0 )
                            addSegment( arrCorner[index], arrCorner[index | bit], prototype, outDrawList );
                    }
                }
            }

            static void addConeLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float32 number    = value.getWorldNumber();
                const float32 range     = value.getWorldRange();
                const float3& origin    = value._frame._origin;
                const float3& axisX     = value._frame._axisX;
                const float3& axisY     = value._frame._axisY;
                const float3& axisZ     = value._frame._axisZ;
                const float32 angle     = clampConeAngle( number );
                const float3  rimCenter = origin + axisZ * range;
                const float32 rimRadius = range * MathUtil::tan( angle );
                addCircle( rimCenter, axisX, axisY, rimRadius, prototype, outDrawList );
                for ( uint32 axis = 0; axis < 2; ++axis )
                {
                    const float3& side = value._frame.getAxis( axis );
                    addSegment( origin, rimCenter + side * rimRadius, prototype, outDrawList );
                    addSegment( origin, rimCenter - side * rimRadius, prototype, outDrawList );
                }
            }

            static void addArrowLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                addArrow( value._frame, value.computeArrowDirection(), prototype, outDrawList );
            }

            static void addHeadingLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                addArrow( value._frame, computeHeadingDirection( value ), prototype, outDrawList );
            }

            /** @brief 틀 원점에서 월드 단위 방향 @p direction 으로 고정 길이 화살표를 긋습니다. */
            static void addArrow( const PropertyShapeFrame& frame, const float3& direction, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float3& origin = frame._origin;
                const float3& axisX  = frame._axisX;
                const float3& axisY  = frame._axisY;
                const float3  tip    = origin + direction * PropertyShapeValue::kArrowLength;
                addSegment( origin, tip, prototype, outDrawList );
                // 화살촉 옆 두 축은 방향에 수직 — 방향이 틀 Y 와 나란하면 틀 X 로 짓는다.
                const float3  reference = MathUtil::abs( direction.dot( axisY ) ) > 1.0f - kParallelLimit ? axisX : axisY;
                const float3  headSideA = direction.cross( reference ).normalizedOr( axisX, MathUtil::kEpsilon );
                const float3  headSideB = direction.cross( headSideA ).normalizedOr( axisY, MathUtil::kEpsilon );
                const float32 headSize  = PropertyShapeValue::kArrowLength * PropertyShapeValue::kArrowHeadRatio;
                const float3  headBase  = tip - direction * headSize;
                const float32 headWidth = headSize * kArrowHeadWidthRatio;
                addSegment( tip, headBase + headSideA * headWidth, prototype, outDrawList );
                addSegment( tip, headBase - headSideA * headWidth, prototype, outDrawList );
                addSegment( tip, headBase + headSideB * headWidth, prototype, outDrawList );
                addSegment( tip, headBase - headSideB * headWidth, prototype, outDrawList );
            }

            static void addCircleLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float32 number = value.getWorldNumber();
                const float3& origin = value._frame._origin;
                const float3& axisX  = value._frame._axisX;
                const float3& axisY  = value._frame._axisY;
                addCircle( origin, axisX, axisY, number, prototype, outDrawList );
            }

            static void addCapsuleLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float32 number = value.getWorldNumber();
                const float32 range  = value.getWorldRange();
                const float3& axisX  = value._frame._axisX;
                const float3& axisY  = value._frame._axisY;
                const float3& axisZ  = value._frame._axisZ;
                const float3  center = value.computeCapsuleCenter();
                const float3  top    = center + axisY * range;
                const float3  bottom = center - axisY * range;
                addCircle( top, axisZ, axisX, number, prototype, outDrawList );
                addCircle( bottom, axisZ, axisX, number, prototype, outDrawList );
                for ( const uint32 axis : { 0u, 2u } )
                {
                    const float3& side = value._frame.getAxis( axis );
                    addSegment( bottom + side * number, top + side * number, prototype, outDrawList );
                    addSegment( bottom - side * number, top - side * number, prototype, outDrawList );
                    addHalfCircle( top, side, axisY, number, prototype, outDrawList );
                    addHalfCircle( bottom, side, -axisY, number, prototype, outDrawList );
                }
            }

            static void addCylinderLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float3  extent = value.getWorldVector();
                const float3& origin = value._frame._origin;
                const float3& axisX  = value._frame._axisX;
                const float3& axisY  = value._frame._axisY;
                const float3& axisZ  = value._frame._axisZ;
                // 옆 두 축(X · Z)의 축 배율이 다르면 타원 기둥이다.
                const float3 top     = origin + axisY * extent._y;
                const float3 bottom  = origin - axisY * extent._y;
                const float3 scaledX = axisX * value._axisScale._x;
                const float3 scaledZ = axisZ * value._axisScale._z;
                addCircle( top, scaledZ, scaledX, extent._x, prototype, outDrawList );
                addCircle( bottom, scaledZ, scaledX, extent._x, prototype, outDrawList );
                for ( const float3& side : { scaledX, scaledZ } )
                {
                    addSegment( bottom + side * extent._x, top + side * extent._x, prototype, outDrawList );
                    addSegment( bottom - side * extent._x, top - side * extent._x, prototype, outDrawList );
                }
            }

            static void addPointsLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                for ( uint32 index = 1; index < static_cast<uint32>( value._listPoint.size() ); ++index )
                {
                    addSegment( value.computeWorldPoint( index - 1 ), value.computeWorldPoint( index ), prototype, outDrawList );
                }
            }

            static void addSpotsLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( value._listPoint.size() ); ++index )
                {
                    addMarker( value._frame, value.computeWorldPoint( index ), prototype, outDrawList );
                }
            }

            static void addPointLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float3 position = value._frame._origin + value._frame.toWorldVector( value.getWorldVector() );
                if ( value._bSceneOrigin == 0 )
                    addSegment( value._frame._origin, position, prototype, outDrawList );
                addMarker( value._frame, position, prototype, outDrawList );
            }

            static void addSectorLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float32 halfAngle = clampSectorAngle( value._number );
                const float32 range     = value._range;
                const float3& origin    = value._frame._origin;
                const float3  first     = origin + computeSectorDirection( value._frame, -halfAngle ) * range;
                float3        previous  = first;
                for ( uint32 index = 1; index <= PropertyShapeValue::kCircleSegmentCount; ++index )
                {
                    const float32 ratio   = static_cast<float32>( index ) / static_cast<float32>( PropertyShapeValue::kCircleSegmentCount );
                    const float3  current = origin + computeSectorDirection( value._frame, halfAngle * ( 2.0f * ratio - 1.0f ) ) * range;
                    addSegment( previous, current, prototype, outDrawList );
                    previous = current;
                }
                addSegment( origin, first, prototype, outDrawList );
                addSegment( origin, previous, prototype, outDrawList );
            }

            static void addRectLines( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                const float32 number       = value.getWorldNumber();
                const float32 range        = value.getWorldRange();
                const float3& origin       = value._frame._origin;
                const float3& axisX        = value._frame._axisX;
                const float3& axisY        = value._frame._axisY;
                const float3& axisZ        = value._frame._axisZ;
                const float3  halfWidth    = axisX * ( number * 0.5f );
                const float3  halfHeight   = axisY * ( range * 0.5f );
                const float3  arrCorner[4] = { origin - halfWidth - halfHeight, origin + halfWidth - halfHeight, origin + halfWidth + halfHeight, origin - halfWidth + halfHeight };
                outDrawList.addLoop( arrCorner, 4, prototype );
                // 빛이 나가는 쪽 — 짧은 변의 절반 길이라 사각형 크기와 함께 자란다(언리얼 Rect Light 의 앞 방향 표시와 같은 자리).
                addSegment( origin, origin + axisZ * ( MathUtil::min( number, range ) * 0.5f ), prototype, outDrawList );
            }

            static void addSphereHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 number = value.getWorldNumber();
                const float3& origin = value._frame._origin;
                for ( uint32 axis = 0; axis < 3; ++axis )
                {
                    // 타원체의 손잡이는 각 축 끝이다 — 그 축의 배율로 놓고, 끈 거리도 그 배율로 나눠 저장 값(반지름)으로 되쓴다.
                    const size_t  first     = outListHandle.size();
                    const float32 axisScale = value._axisScale.data()[axis];
                    addAxisPair( value, componentID, property, PropertyShapeHandleType::Radius, axis, origin, number * axisScale, outListHandle );
                    for ( size_t index = first; index < outListHandle.size(); ++index )
                    {
                        outListHandle[index]._numberScale = value._numberScale * axisScale;
                    }
                }
            }

            static void addBoxHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float3  extent = value.getWorldVector();
                const float3& origin = value._frame._origin;
                for ( uint32 axis = 0; axis < ( value._bPlanar != 0 ? 2u : 3u ); ++axis ) // 평면 상자(float2)는 Z 쪽 손잡이가 없다
                {
                    addAxisPair( value, componentID, property, PropertyShapeHandleType::BoxExtent, axis, origin, extent.data()[axis], outListHandle );
                }
            }

            static void addConeHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 number = value.getWorldNumber();
                const float32 range  = value.getWorldRange();
                const float3& origin = value._frame._origin;
                if ( range >= PropertyShapeValue::kMinExtent )
                {
                    const float3  rimCenter = origin + value._frame._axisZ * range;
                    const float32 rimRadius = range * MathUtil::tan( clampConeAngle( number ) );
                    for ( uint32 axis = 0; axis < 2; ++axis )
                    {
                        addAxisPair( value, componentID, property, PropertyShapeHandleType::ConeAngle, axis, rimCenter, rimRadius, outListHandle );
                    }
                }
                outListHandle.push_back( makeHandle( value, componentID, rangeProperty, PropertyShapeHandleType::ConeRange, 2, 1.0f, origin, value._frame._axisZ, range ) );
            }

            static void addArrowHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float3& origin = value._frame._origin;
                outListHandle.push_back( makeHandle( value, componentID, property, PropertyShapeHandleType::ArrowTip, 2, 1.0f, origin, value.computeArrowDirection(), PropertyShapeValue::kArrowLength ) );
            }

            static void addCircleHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 number = value.getWorldNumber();
                const float3& origin = value._frame._origin;
                for ( uint32 axis = 0; axis < 2; ++axis )
                {
                    addAxisPair( value, componentID, property, PropertyShapeHandleType::Radius, axis, origin, number, outListHandle );
                }
            }

            static void addCapsuleHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 number = value.getWorldNumber();
                const float32 range  = value.getWorldRange();
                const float3& origin = value._frame._origin;
                const float3  center = value.computeCapsuleCenter();
                addAxisPair( value, componentID, property, PropertyShapeHandleType::Radius, 0, center, number, outListHandle );
                addAxisPair( value, componentID, property, PropertyShapeHandleType::Radius, 2, center, number, outListHandle );
                if ( value._bBaseOrigin != 0 )
                {
                    // 바닥이 원점에 붙어 있다 — 꼭대기 손잡이 하나, 거리는 바닥에서 꼭대기까지.
                    PropertyShapeHandle height = makeHandle( value, componentID, rangeProperty, PropertyShapeHandleType::CapsuleHeight, 1, 1.0f, origin, value._frame._axisY,
                                                             kBaseHeightSpan * ( range + number ) );
                    height._heightSpan         = kBaseHeightSpan;
                    outListHandle.push_back( height );
                }
                else
                {
                    addAxisPair( value, componentID, rangeProperty, PropertyShapeHandleType::CapsuleHeight, 1, center, range + number, outListHandle );
                }
            }

            static void addCylinderHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float3  extent = value.getWorldVector();
                const float3& origin = value._frame._origin;
                for ( const uint32 axis : { 0u, 2u } )
                {
                    // 타원 기둥의 반지름 손잡이는 옆 축 끝이다 — 저장 값(float3 의 x)은 어느 쪽이든 하나라 그 축의 배율로 나눠 되쓴다.
                    const size_t  first     = outListHandle.size();
                    const float32 axisScale = value._axisScale.data()[axis];
                    addAxisPair( value, componentID, property, PropertyShapeHandleType::CylinderRadius, axis, origin, extent._x * axisScale, outListHandle );
                    for ( size_t index = first; index < outListHandle.size(); ++index )
                    {
                        outListHandle[index]._vectorScale._x = value._vectorScale._x * axisScale;
                    }
                }
                addAxisPair( value, componentID, property, PropertyShapeHandleType::BoxExtent, 1, origin, extent._y, outListHandle ); // 반 높이 — float3 의 y
            }

            static void addPointsHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( value._listPoint.size() ); ++index )
                {
                    // 점 손잡이는 축이 없다(보는 면 위로 끈다). 방향이 0 이라 그리는 쪽이 시작점에서 밀지 않는다(`EditorViewportProjection::projectHandle`).
                    PropertyShapeHandle handle = makeHandle( value, componentID, property, PropertyShapeHandleType::Point, 0, 1.0f, value.computeWorldPoint( index ), float3{}, 0.0f );
                    handle._vector             = value._listPoint[index];
                    handle._elementIndex       = index;
                    outListHandle.push_back( handle );
                }
            }

            static void addPointHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                const float3 position = value._frame._origin + value._frame.toWorldVector( value.getWorldVector() );
                outListHandle.push_back( makeHandle( value, componentID, property, PropertyShapeHandleType::Offset, 0, 1.0f, position, float3{}, 0.0f ) ); // 축이 없다(`addPointsHandles` 와 같다)
            }

            static void addSectorHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 range  = value._range;
                const float3& origin = value._frame._origin;
                if ( range >= PropertyShapeValue::kMinExtent )
                {
                    // 옆선의 가운데다. 반각이 0 이어도 길이 손잡이(+Z 끝)와 겹치지 않는다.
                    const float32 halfAngle = clampSectorAngle( value._number );
                    for ( const float32 sign : { 1.0f, -1.0f } )
                    {
                        outListHandle.push_back( makeHandle( value, componentID, property, PropertyShapeHandleType::SectorAngle, 0, sign, origin, computeSectorDirection( value._frame, halfAngle * sign ), range * 0.5f ) );
                    }
                }
                outListHandle.push_back( makeHandle( value, componentID, rangeProperty, PropertyShapeHandleType::ConeRange, 2, 1.0f, origin, value._frame._axisZ, range ) );
            }

            static void addHeadingHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& /*rangeProperty*/, vector<PropertyShapeHandle>& outListHandle )
            {
                outListHandle.push_back( makeHandle( value, componentID, property, PropertyShapeHandleType::HeadingAngle, 0, 1.0f, value._frame._origin, computeHeadingDirection( value ), PropertyShapeValue::kArrowLength ) );
            }

            static void addRectHandles( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle )
            {
                const float32 number = value.getWorldNumber();
                const float32 range  = value.getWorldRange();
                const float3& origin = value._frame._origin;
                addAxisPair( value, componentID, property, PropertyShapeHandleType::RectWidth, 0, origin, number * 0.5f, outListHandle );
                addAxisPair( value, componentID, rangeProperty, PropertyShapeHandleType::RectHeight, 1, origin, range * 0.5f, outListHandle );
            }

            // ---------------------------------------------------------------- 배율(`ShapeScale=`)
            static void scaleSphereAxes( const float3& scale, PropertyShapeValue& inoutValue ) { inoutValue._axisScale = scale; }

            static void scaleCylinderAxes( const float3& scale, PropertyShapeValue& inoutValue )
            {
                inoutValue._vectorScale = float3{ 1.0f, scale._y, 1.0f };
                inoutValue._axisScale   = float3{ scale._x, 1.0f, scale._z };
            }

            static void scaleVector( const float3& scale, PropertyShapeValue& inoutValue ) { inoutValue._vectorScale = scale; } // 점 목록 · 상자 · 자리

            static void scaleBoxPhysics( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue ) { inoutValue._vectorScale = shapeScale._halfExtents; }

            static void scaleSpherePhysics( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue ) { inoutValue._numberScale = shapeScale._sphereRadius; }

            static void scaleCirclePhysics( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue ) { inoutValue._numberScale = shapeScale._radius; }

            static void scaleCapsulePhysics( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue )
            {
                inoutValue._numberScale = shapeScale._capsuleRadius;
                inoutValue._rangeScale  = shapeScale._halfHeight;
            }

            /** @brief 반지름(x)은 캡슐 반지름, 반 높이(y)는 Y — 내비 장애물의 원기둥 식과 같다. */
            static void scaleCylinderPhysics( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue )
            {
                inoutValue._vectorScale = float3{ shapeScale._capsuleRadius, shapeScale._halfHeight, 1.0f };
            }
        };
    } // namespace

    const PropertyShapeTypeInfo& PropertyShapeTypeInfo::find( PropertyShapeType type )
    {
        using Internal = PropertyShapeValueInternal;
        using Value    = PropertyShapeValueType;
        // 면광원(Rect) 크기는 물리 배율을 먹지 않는다(스폿 반경과 같다).
        static constexpr EnumArray<PropertyShapeType, PropertyShapeTypeInfo> kArrInfo = EnumArray<PropertyShapeType, PropertyShapeTypeInfo>::makeKeyed( {
            {    PropertyShapeType::Sphere,         { Value::Number, false, true, false, &Internal::scaleSphereAxes, &Internal::scaleSpherePhysics, &Internal::addSphereLines, &Internal::addSphereHandles }},
            {       PropertyShapeType::Box,                      { Value::Vector, false, true, false, &Internal::scaleVector, &Internal::scaleBoxPhysics, &Internal::addBoxLines, &Internal::addBoxHandles }},
            {      PropertyShapeType::Cone,                                                       { Value::Angle, true, false, false, nullptr, nullptr, &Internal::addConeLines, &Internal::addConeHandles }},
            {     PropertyShapeType::Arrow,                                                   { Value::Vector, false, false, false, nullptr, nullptr, &Internal::addArrowLines, &Internal::addArrowHandles }},
            {    PropertyShapeType::Circle,                            { Value::Number, false, true, false, nullptr, &Internal::scaleCirclePhysics, &Internal::addCircleLines, &Internal::addCircleHandles }},
            {   PropertyShapeType::Capsule,                           { Value::Number, true, true, true, nullptr, &Internal::scaleCapsulePhysics, &Internal::addCapsuleLines, &Internal::addCapsuleHandles }},
            {  PropertyShapeType::Cylinder, { Value::Vector, false, true, false, &Internal::scaleCylinderAxes, &Internal::scaleCylinderPhysics, &Internal::addCylinderLines, &Internal::addCylinderHandles }},
            {    PropertyShapeType::Points,                                { Value::PointList, false, true, false, &Internal::scaleVector, nullptr, &Internal::addPointsLines, &Internal::addPointsHandles }},
            {      PropertyShapeType::Rect,                                                       { Value::Number, true, true, false, nullptr, nullptr, &Internal::addRectLines, &Internal::addRectHandles }},
            {     PropertyShapeType::Point,                                     { Value::Vector, false, true, false, &Internal::scaleVector, nullptr, &Internal::addPointLines, &Internal::addPointHandles }},
            {     PropertyShapeType::Spots,                                 { Value::PointList, false, true, false, &Internal::scaleVector, nullptr, &Internal::addSpotsLines, &Internal::addPointsHandles }},
            {    PropertyShapeType::Sector,                                                   { Value::Angle, true, false, false, nullptr, nullptr, &Internal::addSectorLines, &Internal::addSectorHandles }},
            {   PropertyShapeType::Heading,                                                { Value::Angle, false, false, false, nullptr, nullptr, &Internal::addHeadingLines, &Internal::addHeadingHandles }},
            {PropertyShapeType::SoundRange,                                                             { Value::SoundEvent, false, false, false, nullptr, nullptr, &Internal::addSoundRangeLines, nullptr }},
        } );
        return kArrInfo[type];
    }

    const float3& PropertyShapeFrame::getAxis( uint32 axis ) const
    {
        return axis == 0 ? _axisX : ( axis == 1 ? _axisY : _axisZ );
    }

    float3 PropertyShapeFrame::toWorldVector( const float3& local ) const
    {
        return _axisX * local._x + _axisY * local._y + _axisZ * local._z;
    }

    float3 PropertyShapeFrame::toLocalVector( const float3& world ) const
    {
        return float3{ world.dot( _axisX ), world.dot( _axisY ), world.dot( _axisZ ) };
    }

    bool PropertyShapeHandle::isSameHandle( const PropertyShapeHandle& other ) const
    {
        return _componentID == other._componentID && _listProperty == other._listProperty && _listIndex == other._listIndex && _property == other._property && _type == other._type &&
               _elementIndex == other._elementIndex && _axis == other._axis && _sign == other._sign;
    }

    float32 PropertyShapeHandle::computeDraggedNumber( const Ray& ray ) const
    {
        // 끈 거리 · 잡은 값은 월드다 — 저장 값은 그 값의 배율로 나눈다(손잡이는 배율이 `kMinScale` 이상일 때만 선다).
        const float32 distance = Ray::computeClosestAxisParameter( ray, _center, _direction );
        switch ( _type )
        {
            case PropertyShapeHandleType::SectorAngle:
            {
                const optional<float3> hit = PropertyShapeValueInternal::findGroundHit( _frame, ray );
                return hit.has_value() ? MathUtil::atan2( MathUtil::abs( hit->_x ), hit->_z ) : _number;
            }
            case PropertyShapeHandleType::HeadingAngle:
            {
                const optional<float3> hit = PropertyShapeValueInternal::findGroundHit( _frame, ray );
                if ( hit.has_value() == false )
                    return _number;
                const float32 angle = MathUtil::atan2( hit->_z, hit->_x );
                return angle + MathUtil::kTwoPi * MathUtil::round( ( _number - angle ) / MathUtil::kTwoPi ); // 잡은 값에서 반 바퀴 안의 같은 방향
            }
            case PropertyShapeHandleType::ConeAngle:
            {
                return PropertyShapeValueInternal::clampConeAngle( MathUtil::atan2( MathUtil::max( distance, 0.0f ), _range ) );
            }
            case PropertyShapeHandleType::CapsuleHeight:
            {
                return MathUtil::max( ( distance - _heightSpan * _number ) / _heightSpan, 0.0f ) / _rangeScale; // 꼭대기는 반구 끝 — 반지름을 빼면 원기둥 반 높이
            }
            case PropertyShapeHandleType::ConeRange:
            {
                return MathUtil::max( distance, PropertyShapeValue::kMinExtent ) / _rangeScale;
            }
            case PropertyShapeHandleType::RectWidth:
            {
                return MathUtil::max( 2.0f * distance, PropertyShapeValue::kMinExtent ) / _numberScale;
            }
            case PropertyShapeHandleType::RectHeight:
            {
                return MathUtil::max( 2.0f * distance, PropertyShapeValue::kMinExtent ) / _rangeScale;
            }
            default:
            {
                return MathUtil::max( distance, PropertyShapeValue::kMinExtent ) / _numberScale; // 끈 거리가 곧 값이다
            }
        }
    }

    float3 PropertyShapeHandle::computeDraggedVector( const Ray& ray ) const
    {
        float3 result = _vector;
        if ( _type == PropertyShapeHandleType::CylinderRadius )
        {
            result._x = MathUtil::max( Ray::computeClosestAxisParameter( ray, _center, _direction ), PropertyShapeValue::kMinExtent ) / _vectorScale._x;
            return result;
        }
        if ( _type == PropertyShapeHandleType::BoxExtent )
        {
            result.data()[_axis] = MathUtil::max( Ray::computeClosestAxisParameter( ray, _center, _direction ), PropertyShapeValue::kMinExtent ) / _vectorScale.data()[_axis];
            return result;
        }
        // 화살표 · 점: 잡은 자리를 지나 레이에 수직인 평면 위로 끈다(레이에서 잡은 자리에 가장 가까운 점). 화살표는 원점에서 그 점 쪽이 새 방향이다.
        const float32 alongRay = ( _position - ray._origin ).dot( ray._direction );
        float3        target   = ray.getPoint( alongRay );
        if ( _type == PropertyShapeHandleType::Point || _type == PropertyShapeHandleType::Offset )
        {
            if ( _bPlanar != SW_FALSE )
            {
                // float2 자리는 틀의 XY 평면 위에서만 움직인다. 보는 면 위의 점을 평면에 눕히면 마우스를 벗어난다.
                float32 distance = 0.0f;
                if ( Ray::intersectPlane( ray, _position, _frame._axisZ, MathUtil::kMaxFloat, distance ) == false )
                    return _vector;
                target = ray.getPoint( distance );
            }
            const float3 local = _frame.toLocalVector( target - _frame._origin );
            return float3{ local._x / _vectorScale._x, local._y / _vectorScale._y, local._z / _vectorScale._z };
        }
        const float3  worldDir  = ( target - _frame._origin ).normalizedOr( _direction, PropertyShapeValue::kMinExtent );
        const float32 length    = _vector.getLength();
        const float32 keptScale = length > MathUtil::kEpsilon ? length : 1.0f;
        result                  = _frame.toLocalVector( worldDir ) * keptScale;
        return result;
    }

    float3 PropertyShapeValue::computeArrowDirection() const
    {
        return _frame.toWorldVector( _vector ).normalizedOr( _frame._axisZ, MathUtil::kEpsilon );
    }

    float3 PropertyShapeValue::computeCapsuleCenter() const
    {
        return _bBaseOrigin != 0 ? _frame._origin + _frame._axisY * ( getWorldRange() + getWorldNumber() ) : _frame._origin;
    }

    void PropertyShapeValue::addLines( const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList ) const
    {
        PropertyShapeTypeInfo::find( _type )._addLines( *this, prototype, outDrawList );
    }

    float3 PropertyShapeValue::computeWorldPoint( uint32 index ) const
    {
        return _frame._origin + _frame.toWorldVector( float3::multiply( _listPoint[index], _vectorScale ) );
    }

    void PropertyShapeValue::collectHandles( uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle ) const
    {
        const float32 smallestScale = MathUtil::min( MathUtil::min( MathUtil::min( _numberScale, _rangeScale ), MathUtil::min( _vectorScale._x, MathUtil::min( _vectorScale._y, _vectorScale._z ) ) ),
                                                     MathUtil::min( _axisScale._x, MathUtil::min( _axisScale._y, _axisScale._z ) ) );
        if ( smallestScale < kMinScale )
            return; // 배율 0 — 끈 거리를 저장 값으로 되돌릴 수 없다
        const PropertyShapeTypeInfo& info = PropertyShapeTypeInfo::find( _type );
        if ( info._collectHandles != nullptr )
            info._collectHandles( *this, componentID, property, rangeProperty, outListHandle );
    }
} // namespace sw::editor
