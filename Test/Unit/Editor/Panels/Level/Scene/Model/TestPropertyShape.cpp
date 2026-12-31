// 선언형 모양(`Meta = "Shape=…"`) — 메타 읽기(PropertyShapeHandleSession::Info), 모양 선 · 손잡이 계산(PropertyShapeValue · PropertyShapeHandle), 편집 요청으로 쓰기.
// 명령 순서(공통 `EditorHandleDragTracker`)는 TestEditorHandleDragTracker 가 본다.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/Math/Radians.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Panels/Level/Scene/Model/PropertyShapeHandleViewModel.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/RayTestInput.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPropertyShape )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct PropertyShapeHandleViewModelTestAccess @brief `PropertyShapeHandleViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PropertyShapeHandleViewModelTestAccess
    {
        static constexpr const utf8* kApplyDrag = "applyDrag";
        static constexpr const utf8* kComputeDragResult = "computeDragResult";

        static bool                    applyDrag( Component& component, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry ) { return test::ReflectedMethod<bool( Component&, const PropertyShapeHandle&, const Ray&, const TypeRegistry& )>::callStatic<PropertyShapeHandleViewModel>( kApplyDrag, component, handle, ray, registry ); }
        static PropertyShapeDragResult computeDragResult( bool bCommit, bool bChanged, bool bSnapshot, EditorSceneEditRoute route, bool bObjectAlive ) { return test::ReflectedMethod<PropertyShapeDragResult( bool, bool, bool, EditorSceneEditRoute, bool )>::callStatic<PropertyShapeHandleViewModel>( kComputeDragResult, bCommit, bChanged, bSnapshot, route, bObjectAlive ); }
    };

    using sw::editor::PropertyShapeHandle;
    using sw::editor::PropertyShapeHandleType;
    using sw::editor::PropertyShapeType;
    using sw::editor::PropertyShapeValue;

    struct PropertyShapeTestInternal
    {
        static constexpr float32 kTolerance = sw::MathUtil::kLooseEpsilon;

        /** @brief 원점 (1, 2, 3) 에 놓인 회전 없는 모양 값입니다. */
        static PropertyShapeValue makeValue( PropertyShapeType type )
        {
            PropertyShapeValue value{};
            value._type          = type;
            value._frame._origin = sw::float3{ 1.0f, 2.0f, 3.0f };
            return value;
        }

        static const PropertyShapeHandle* findHandle( const sw::vector<PropertyShapeHandle>& listHandle, PropertyShapeHandleType type, uint32 axis, float32 sign )
        {
            for ( const PropertyShapeHandle& handle : listHandle )
            {
                const bool bSameAxis = handle._type == type && handle._axis == axis;
                if ( bSameAxis && handle._sign == sign )
                    return &handle;
            }
            return nullptr;
        }

        /** @brief 인스펙터에서 저작하는 칸이면 true 입니다(실행 상태 · 읽기 전용 · 숨긴 칸 · 따로 그리는 칸은 뺀다). */
        static bool isAuthoredInInspector( const sw::PropertyInfo& prop )
        {
            const bool bEditable = prop._metadata->isAuthored() && prop._metadata->hasFlag( sw::PropertyMetadataFlag::ReadOnly ) == false;
            return bEditable && prop._metadata->getEditor()._inspector == sw::PropertyEditorMetadata::InspectorMode::Default;
        }

        /** @brief 씬에 자리 · 크기 · 방향을 가질 수 있는 칸이면 true 입니다. 길이 하나(float32)는 이름이 반지름 · 사거리 · 범위일 때만이다(높이 · 두께 · 속도 문턱까지 묻지 않는다). */
        static bool isSpatial( const sw::PropertyInfo& prop )
        {
            const string_view type = prop._typeName.view();
            const bool        bVector = type == "float3" || type == "vector<float3>";
            if ( bVector || type == "Radians" )
                return true;
            if ( prop._metadata->_unit != sw::ReflectUnitType::Meter )
                return false;
            const sw::string name     = sw::StringUtil::toLower( prop._name.c_str() );
            const bool       bExtents = name.find( "radius" ) != sw::string::npos || name.find( "range" ) != sw::string::npos || name.find( "reach" ) != sw::string::npos || name.find( "extent" ) != sw::string::npos;
            return type == "float2" || ( type == "float32" && bExtents );
        }

        /** @brief 같은 형식의 다른 선언이 칸 @p target 을 둘째 값 · 원점 · 회전으로 가리키면 true 입니다. */
        static bool isReferencedByShape( const sw::TypeInfo& type, const sw::PropertyInfo& target )
        {
            for ( const sw::PropertyInfo& prop : type.getProperties() )
            {
                for ( const utf8* pKey : { "ShapeRange", "ShapeCenter", "ShapeRotation" } )
                {
                    const sw::string* pName = prop.findCustomMeta( sw::hashed_string( pKey ) );
                    if ( pName != nullptr && target._name.view() == string_view( *pName ) )
                        return true;
                }
            }
            return false;
        }

        static void appendFailure( const sw::TypeInfo& type, const sw::PropertyInfo& prop, sw::string& inoutFailures )
        {
            inoutFailures += type._name.c_str();
            inoutFailures += '.';
            inoutFailures += prop._name.c_str();
            inoutFailures += ' ';
        }
    };
} // namespace

/**
 * @brief [PropertyShapeTest] 구는 축마다 양 · 음 손잡이 여섯을 반지름 거리에 두고, 손잡이를 끈 자리의 거리가 새 반지름이다(아래는 `kMinExtent`). 결함이면 손잡이가 모양 밖에 뜬다
 */
SW_TEST_CASE( PropertyShapeTest, SphereHandlesSitOnTheRadiusAndDragToTheRayDistance )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Sphere );
    value._number            = 2.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 7, sw::hashed_string( "_radius" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listHandle.size() );
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    SW_EXPECT_NEAR( 3.0f, pPlusX->_position._x, Internal::kTolerance );
    SW_EXPECT_EQUAL( uint64{ 7 }, pPlusX->_componentID );
    SW_EXPECT_FALSE( pPlusX->isVectorValue() );

    // 손잡이 축(+X) 위 x = 1 + 5 를 위에서 내려다 본다 — 중심에서 5 m.
    const sw::Ray down = sw::test::RayTestInput::makeToward( sw::float3{ 6.0f, 10.0f, 3.0f }, sw::float3{ 6.0f, 2.0f, 3.0f } );
    SW_EXPECT_NEAR( 5.0f, pPlusX->computeDraggedNumber( down ), Internal::kTolerance );
    // 반대편으로 끌면 가장 작은 길이에서 멈춘다.
    const sw::Ray behind = sw::test::RayTestInput::makeToward( sw::float3{ -4.0f, 10.0f, 3.0f }, sw::float3{ -4.0f, 2.0f, 3.0f } );
    SW_EXPECT_NEAR( PropertyShapeValue::kMinExtent, pPlusX->computeDraggedNumber( behind ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 상자 손잡이는 잡은 축의 반 크기만 바꾸고 나머지 축은 지킨다. 결함이면 한 면을 끌 때 다른 면이 따라 움직인다
 */
SW_TEST_CASE( PropertyShapeTest, BoxHandleChangesOnlyItsAxis )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Box );
    value._vector            = sw::float3{ 1.0f, 2.0f, 3.0f };
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 1, sw::hashed_string( "_halfExtents" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listHandle.size() );
    const PropertyShapeHandle* pMinusY = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 1, -1.0f );
    SW_REQUIRE_NOT_NULL( pMinusY );
    SW_EXPECT_NEAR( 0.0f, pMinusY->_position._y, Internal::kTolerance ); // 원점 y 2 에서 -2
    SW_EXPECT_TRUE( pMinusY->isVectorValue() );

    // -Y 축 위 y = 2 - 4 를 옆(+X)에서 본다.
    const sw::Ray    side = sw::test::RayTestInput::makeToward( sw::float3{ 10.0f, -2.0f, 3.0f }, sw::float3{ 1.0f, -2.0f, 3.0f } );
    const sw::float3 size = pMinusY->computeDraggedVector( side );
    SW_EXPECT_NEAR( 1.0f, size._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 4.0f, size._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, size._z, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 원뿔은 반각 손잡이 넷(테두리 원)과 길이 손잡이 하나(축 끝, 길이 프로퍼티)를 두고, 반각은 축에서 끈 거리의 atan 이다. 결함이면 길이 손잡이가 반각 프로퍼티에 쓴다
 */
SW_TEST_CASE( PropertyShapeTest, ConeHandlesEditAngleAndRange )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Cone );
    value._number            = 0.5f;
    value._range             = 4.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 3, sw::hashed_string( "_outerConeAngle" ), sw::hashed_string( "_radius" ), listHandle );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listHandle.size() );

    const PropertyShapeHandle* pRange = Internal::findHandle( listHandle, PropertyShapeHandleType::ConeRange, 2, 1.0f );
    SW_REQUIRE_NOT_NULL( pRange );
    SW_EXPECT_TRUE( pRange->_property == sw::hashed_string( "_radius" ) );
    SW_EXPECT_NEAR( 7.0f, pRange->_position._z, Internal::kTolerance );

    const PropertyShapeHandle* pAngle = Internal::findHandle( listHandle, PropertyShapeHandleType::ConeAngle, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pAngle );
    SW_EXPECT_TRUE( pAngle->_property == sw::hashed_string( "_outerConeAngle" ) );
    SW_EXPECT_NEAR( 1.0f + 4.0f * sw::MathUtil::tan( 0.5f ), pAngle->_position._x, Internal::kTolerance );
    // 테두리 원 중심(1, 2, 7)에서 +X 로 4 m — 반각 45°.
    const sw::Ray down = sw::test::RayTestInput::makeToward( sw::float3{ 5.0f, 10.0f, 7.0f }, sw::float3{ 5.0f, 2.0f, 7.0f } );
    SW_EXPECT_NEAR( sw::MathUtil::kPi * 0.25f, pAngle->computeDraggedNumber( down ), Internal::kTolerance );
    // 아주 멀리 끌어도 90° 앞에서 멈춘다.
    const sw::Ray far = sw::test::RayTestInput::makeToward( sw::float3{ 1000.0f, 10.0f, 7.0f }, sw::float3{ 1000.0f, 2.0f, 7.0f } );
    SW_EXPECT_NEAR( PropertyShapeValue::kMaxConeAngle, pAngle->computeDraggedNumber( far ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 화살표 끝을 끌면 끈 자리 쪽으로 로컬 방향을 돌리고 잡은 길이를 지킨다. 결함이면 방향 값의 길이(발사 속도의 배율)가 끌기마다 바뀐다
 */
SW_TEST_CASE( PropertyShapeTest, ArrowDragTurnsTheDirectionAndKeepsItsLength )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Arrow );
    value._vector            = sw::float3{ 0.0f, 0.0f, 2.0f };
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 5, sw::hashed_string( "_localDirection" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHandle.size() );
    const PropertyShapeHandle& tip = listHandle[0];
    SW_EXPECT_NEAR( 3.0f + PropertyShapeValue::kArrowLength, tip._position._z, Internal::kTolerance );

    // 끝(1, 2, 4)을 지나 레이에 수직인 평면에서 원점의 +X 쪽 (2, 2, 3) 을 가리킨다 — 레이는 위에서 아래로.
    const sw::Ray    down      = sw::test::RayTestInput::makeToward( sw::float3{ 2.0f, 10.0f, 3.0f }, sw::float3{ 2.0f, 2.0f, 3.0f } );
    const sw::float3 direction = tip.computeDraggedVector( down );
    SW_EXPECT_NEAR( 2.0f, direction._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.0f, direction._z, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 모양마다 긋는 선 수 — 구는 원 셋, 상자는 모서리 12, 원뿔은 테두리 원과 옆선 넷, 화살표는 대와 날개 넷, 자리는 원점에서 온 선과 십자, 부채꼴은 호와 옆선 둘, 소리 거리는 구 둘. 결함이면 상자 모서리가 겹치거나 빠진다
 */
SW_TEST_CASE( PropertyShapeTest, LineCountsPerShape )
{
    using Internal = PropertyShapeTestInternal;
    const sw::editor::EditorVisualizerLine prototype{};
    const auto                             countLines = [&]( PropertyShapeType type )
    {
        PropertyShapeValue value = Internal::makeValue( type );
        value._number            = 0.4f;
        value._range             = 2.0f;
        value._vector            = sw::float3{ 1.0f, 1.0f, 1.0f };
        sw::editor::EditorVisualizerDrawList drawList;
        value.addLines( prototype, drawList );
        return drawList._listLine.size();
    };
    const size_t circle = PropertyShapeValue::kCircleSegmentCount;
    SW_EXPECT_EQUAL( circle * 3, countLines( PropertyShapeType::Sphere ) );
    SW_EXPECT_EQUAL( size_t{ 12 }, countLines( PropertyShapeType::Box ) );
    SW_EXPECT_EQUAL( circle + 4, countLines( PropertyShapeType::Cone ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, countLines( PropertyShapeType::Arrow ) );
    SW_EXPECT_EQUAL( circle, countLines( PropertyShapeType::Circle ) );
    SW_EXPECT_EQUAL( circle * 2 + 4 + circle * 2, countLines( PropertyShapeType::Capsule ) ); // 끝 원 둘 · 옆선 넷 · 반원 넷(반원 하나가 원의 절반)
    SW_EXPECT_EQUAL( circle * 2 + 4, countLines( PropertyShapeType::Cylinder ) );             // 위 · 아래 원 둘 · 옆선 넷
    SW_EXPECT_EQUAL( size_t{ 0 }, countLines( PropertyShapeType::Points ) );                  // 점이 없으면 선도 없다
    SW_EXPECT_EQUAL( size_t{ 5 }, countLines( PropertyShapeType::Rect ) );                    // 변 넷 · 빛 쪽 선 하나
    SW_EXPECT_EQUAL( size_t{ 4 }, countLines( PropertyShapeType::Point ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countLines( PropertyShapeType::Spots ) );
    SW_EXPECT_EQUAL( circle + 2, countLines( PropertyShapeType::Sector ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, countLines( PropertyShapeType::Heading ) );
    SW_EXPECT_EQUAL( circle * 6, countLines( PropertyShapeType::SoundRange ) );
}

/**
 * @brief [PropertyShapeTest] 사각형은 너비 손잡이 둘(±X 변 가운데)과 높이 손잡이 둘(±Y, 높이 프로퍼티)을 두고, 가운데가 원점이라 끈 거리의 두 배가 새 크기다. 결함이면 끌 때 사각형이 반만 자란다
 */
SW_TEST_CASE( PropertyShapeTest, RectHandlesEditWidthAndHeightAroundTheCenter )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Rect );
    value._number            = 2.0f;
    value._range             = 1.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 9, sw::hashed_string( "_sourceWidth" ), sw::hashed_string( "_sourceHeight" ), listHandle );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listHandle.size() );

    const PropertyShapeHandle* pWidth = Internal::findHandle( listHandle, PropertyShapeHandleType::RectWidth, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pWidth );
    SW_EXPECT_TRUE( pWidth->_property == sw::hashed_string( "_sourceWidth" ) );
    SW_EXPECT_NEAR( 2.0f, pWidth->_position._x, Internal::kTolerance ); // 원점 x 1 에서 반 너비 1
    const PropertyShapeHandle* pHeight = Internal::findHandle( listHandle, PropertyShapeHandleType::RectHeight, 1, -1.0f );
    SW_REQUIRE_NOT_NULL( pHeight );
    SW_EXPECT_TRUE( pHeight->_property == sw::hashed_string( "_sourceHeight" ) );
    SW_EXPECT_NEAR( 1.5f, pHeight->_position._y, Internal::kTolerance ); // 원점 y 2 에서 반 높이 0.5 아래

    // +X 축 위 x = 1 + 3 을 위에서 내려다 본다 — 가운데에서 3 m 라 너비 6 m.
    const sw::Ray down = sw::test::RayTestInput::makeToward( sw::float3{ 4.0f, 10.0f, 3.0f }, sw::float3{ 4.0f, 2.0f, 3.0f } );
    SW_EXPECT_NEAR( 6.0f, pWidth->computeDraggedNumber( down ), Internal::kTolerance );
    // -Y 축 위 y = 2 - 2 를 옆(+X)에서 본다 — 높이 4 m.
    const sw::Ray side = sw::test::RayTestInput::makeToward( sw::float3{ 10.0f, 0.0f, 3.0f }, sw::float3{ 1.0f, 0.0f, 3.0f } );
    SW_EXPECT_NEAR( 4.0f, pHeight->computeDraggedNumber( side ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 점 목록 — 점마다 손잡이 하나가 배율 · 축을 먹인 월드 자리에 서고, 보는 면 위로 끈 자리를 저장 값으로 되돌린다
 */
SW_TEST_CASE( PropertyShapeTest, PointHandlesSitOnTheWorldPointsAndWriteTheStoredPoint )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Points );
    value._vectorScale       = sw::float3{ 2.0f, 1.0f, 1.0f };
    value._listPoint         = {
        sw::float3{0.0f, 0.0f, 0.0f},
        sw::float3{1.0f, 0.0f, 0.0f},
        sw::float3{1.0f, 0.0f, 4.0f}
    };
    sw::editor::EditorVisualizerDrawList drawList;
    value.addLines( sw::editor::EditorVisualizerLine{}, drawList );
    SW_EXPECT_EQUAL( size_t{ 2 }, drawList._listLine.size() );

    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 7, sw::hashed_string( "_listPoint" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listHandle.size() );
    SW_EXPECT_TRUE( listHandle[0].isSameHandle( listHandle[0] ) );
    SW_EXPECT_FALSE( listHandle[0].isSameHandle( listHandle[1] ) ); // 자리만 다른 점은 다른 손잡이다
    SW_EXPECT_NEAR( 3.0f, listHandle[1]._position._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 2.0f, listHandle[1]._position._y, Internal::kTolerance );

    // 위에서 내려다보는 레이 — 높이를 지킨 채 수평으로 끌린다. 월드 x 5 는 원점 1 · 배율 2 라 저장 값 2 다.
    const sw::Ray    down    = sw::test::RayTestInput::makeToward( sw::float3{ 5.0f, 12.0f, 6.0f }, sw::float3{ 5.0f, 0.0f, 6.0f } );
    const sw::float3 dragged = listHandle[1].computeDraggedVector( down );
    SW_EXPECT_NEAR( 2.0f, dragged._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.0f, dragged._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, dragged._z, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 점 손잡이 끌기는 그 원소만 편집 요청으로 쓴다 — 강 경로(WaterBodyComponent)의 둘째 점만 옮겨지고, 없는 자리는 쓰지 않는다
 */
SW_TEST_CASE( PropertyShapeTest, ApplyDragWritesOnlyThePickedPoint )
{
    using Internal = PropertyShapeTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "River" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::WaterBodyComponent* pWater = pObject->addComponent<sw::WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setRiverPath( {
                              sw::float3{0.0f, 0.0f, 0.0f},
                              sw::float3{2.0f, 0.0f, 0.0f}
    },
                          4.0f );

    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Points );
    value._frame._origin     = sw::float3{};
    value._listPoint         = pWater->getRiverPoints();
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( pWater->getComponentID(), sw::hashed_string( "_listRiverPoint" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listHandle.size() );

    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::Ray           down     = sw::test::RayTestInput::makeToward( sw::float3{ 5.0f, 10.0f, 1.0f }, sw::float3{ 5.0f, 0.0f, 1.0f } );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::applyDrag( *pWater, listHandle[1], down, registry ) );
    SW_EXPECT_NEAR( 0.0f, pWater->getRiverPoints()[0]._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 5.0f, pWater->getRiverPoints()[1]._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, pWater->getRiverPoints()[1]._z, Internal::kTolerance );

    PropertyShapeHandle gone = listHandle[1];
    gone._elementIndex       = 5;
    SW_EXPECT_FALSE( PropertyShapeHandleViewModelTestAccess::applyDrag( *pWater, gone, down, registry ) );
}

/**
 * @brief [PropertyShapeTest] 빛 컴포넌트의 메타 선언 — 점광은 반경 구 하나, 스폿은 안 · 밖 반각 원뿔 둘이 길이로 반경을 가리킨다. 결함이면 선언이 그려지지 않거나 길이 프로퍼티가 빠진다
 */
SW_TEST_CASE( PropertyShapeTest, LightComponentsDeclareTheirShapes )
{
    const sw::TypeInfo* pPointType = sw::TypeCastUtil::findStaticType<sw::PointLightComponent>();
    const sw::TypeInfo* pSpotType  = sw::TypeCastUtil::findStaticType<sw::SpotLightComponent>();
    SW_REQUIRE_NOT_NULL( pPointType );
    SW_REQUIRE_NOT_NULL( pSpotType );

    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pPointType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDecl.size() );
    SW_EXPECT_TRUE( listDecl[0]._type == PropertyShapeType::Sphere );
    SW_EXPECT_TRUE( listDecl[0]._pProperty->_name == sw::hashed_string( "_radius" ) );
    SW_EXPECT_NULL( listDecl[0]._pRangeProperty );

    listDecl.clear();
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pSpotType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecl.size() );
    for ( const sw::editor::PropertyShapeHandleSession::Info& decl : listDecl )
    {
        SW_EXPECT_TRUE( decl._type == PropertyShapeType::Cone );
        SW_REQUIRE_NOT_NULL( decl._pRangeProperty );
        SW_EXPECT_TRUE( decl._pRangeProperty->_name == sw::hashed_string( "_radius" ) );
    }
}

/**
 * @brief [PropertyShapeTest] 등록된 모든 타입의 `Shape=` 선언이 바르다(모양 이름 · 값 형식 · 원뿔 길이 프로퍼티). 결함이면 그 타입의 모양이 에디터에서 말없이 사라지고 오류 로그만 남는다
 */
SW_TEST_CASE( PropertyShapeTest, EveryRegisteredDeclarationIsWellFormed )
{
    const sw::TypeRegistry&                   registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    sw::string                                failures; // 틀린 타입 이름 — 비교가 실패하면 글로 보인다
    registry.forEachType( [&]( const sw::TypeInfo& type )
    {
        listDecl.clear();
        if ( sw::editor::PropertyShapeHandleSession::Info::collect( type, listDecl ).has_value() == false )
        {
            failures += type._fullyQualifiedName.c_str();
            failures += ' ';
        }
    } );
    SW_EXPECT_EQUAL( sw::string{}, failures );
}

/**
 * @brief [PropertyShapeTest] 컴포넌트와 그 구조체 칸의 저작 공간 칸(float3 · Radians · 점 목록, 미터 단위 float2, 미터 단위 반지름 · 사거리 · 범위)은 모양이나 `Shape=None` 을 적는다.
 *        다른 선언이 `ShapeRange=` · `ShapeCenter=` · `ShapeRotation=` 으로 가리키는 칸과 색 칸은 그것으로 충분하다. 결함이면 새 반경 속성이 화면에 없는데 빠뜨린 것인지 정한 것인지 알 수 없다
 */
SW_TEST_CASE( PropertyShapeTest, EverySpatialPropertyDeclaresItsShape )
{
    using Internal                       = PropertyShapeTestInternal;
    const sw::TypeRegistry& registry     = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::TypeInfo*     pComponent   = sw::TypeCastUtil::findStaticType<sw::Component>();
    int32                   checkedCount = 0;
    sw::string              failures;
    SW_REQUIRE_NOT_NULL( pComponent );
    const auto validateType = [&]( const sw::TypeInfo& type )
    {
        for ( const sw::PropertyInfo& prop : type.getProperties() )
        {
            if ( Internal::isAuthoredInInspector( prop ) == false || Internal::isSpatial( prop ) == false )
                continue;
            ++checkedCount;
            const bool bDeclared = prop.findCustomMeta( sw::hashed_string( "Shape" ) ) != nullptr || sw::editor::PropertyGridLayout::isColorRequested( prop ) || Internal::isReferencedByShape( type, prop );
            if ( bDeclared == false )
                Internal::appendFailure( type, prop, failures );
        }
    };
    registry.forEachType( [&]( const sw::TypeInfo& type )
    {
        if ( type.isDerivedFrom( pComponent ) == false )
            return;
        validateType( type );
        for ( const sw::PropertyInfo& prop : type.getProperties() )
        {
            const sw::TypeInfo* pFieldType = registry.findType( prop.findFlatSequence() != nullptr ? prop._container._elementTypeName : prop._typeName );
            if ( pFieldType != nullptr && Internal::isAuthoredInInspector( prop ) )
                validateType( *pFieldType );
        }
    } );
    SW_EXPECT_EQUAL( sw::string{}, failures );
    SW_EXPECT_TRUE( checkedCount > 0 ); // 등록 표가 비면 아무것도 보지 않고 통과한다
}

/**
 * @brief [PropertyShapeTest] 이름이 색(color · tint)인 float3 · float4 칸은 `Color` · `ColorHDR` 이나 `Shape=None`(색이 아닌 배수)을 적는다. 인스펙터는 이름으로 짐작하지 않는다.
 *        결함이면 색 속성이 색 선택기 없이 숫자 칸으로 나온다
 */
SW_TEST_CASE( PropertyShapeTest, EveryColorPropertyIsDeclared )
{
    static const sw::hashed_string s_float3( "float3" );
    static const sw::hashed_string s_float4( "float4" );
    int32                          checkedCount = 0;
    sw::string                     failures;
    sw::editor::PropertyGridViewModel::getTypeRegistry().forEachType( [&]( const sw::TypeInfo& type )
    {
        for ( const sw::PropertyInfo& prop : type.getProperties() )
        {
            const sw::hashed_string& valueType = prop._bIsContainer != SW_FALSE ? prop._container._elementTypeName : prop._typeName; // 목록 · 맵의 원소도 같은 칸으로 그린다
            const bool bVector = valueType == s_float3 || valueType == s_float4;
            const sw::string name    = sw::StringUtil::toLower( prop._name.c_str() );
            const bool       bNamed  = name.find( "color" ) != sw::string::npos || name.find( "tint" ) != sw::string::npos;
            if ( bVector == false || bNamed == false )
                continue;
            ++checkedCount;
            if ( sw::editor::PropertyGridLayout::isColorRequested( prop ) == false && prop.findCustomMeta( sw::hashed_string( "Shape" ) ) == nullptr )
                PropertyShapeTestInternal::appendFailure( type, prop, failures );
        }
    } );
    SW_EXPECT_EQUAL( sw::string{}, failures );
    SW_EXPECT_TRUE( checkedCount > 0 );
}

/**
 * @brief [PropertyShapeTest] 자리 하나 — 손잡이는 틀 위의 그 자리에 서고 끈 자리를 배율로 나눠 되쓴다. float2 는 눕힌 틀(`ShapeAxes=Ground`)의 평면 위에서만 움직인다.
 *        결함이면 비스듬히 보며 끈 float2 자리가 마우스를 벗어나거나 배율 있는 오브젝트의 좌석이 두 배로 튄다
 */
SW_TEST_CASE( PropertyShapeTest, PointHandleMovesInTheFramePlane )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Point );
    value._vector            = sw::float3{ 1.0f, 0.0f, 2.0f };
    value._vectorScale       = sw::float3{ 2.0f, 2.0f, 2.0f };
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 1, sw::hashed_string( "_seatOffset" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHandle.size() );
    SW_EXPECT_TRUE( listHandle[0].isVectorValue() );
    SW_EXPECT_NEAR( 3.0f, listHandle[0]._position._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 7.0f, listHandle[0]._position._z, Internal::kTolerance );
    const sw::float3 moved = listHandle[0].computeDraggedVector( sw::test::RayTestInput::makeToward( sw::float3{ 5.0f, 12.0f, 3.0f }, sw::float3{ 5.0f, 2.0f, 3.0f } ) );
    SW_EXPECT_NEAR( 2.0f, moved._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.0f, moved._z, Internal::kTolerance );

    // 땅에 눕힌 float2: 저장 y 가 월드 Z 다. 비스듬한 레이도 땅과 만난 자리(5, 2, 7)를 쓴다.
    value._vector       = sw::float3{ 1.0f, 2.0f, 0.0f };
    value._vectorScale  = sw::float3{ 1.0f, 1.0f, 1.0f };
    value._bPlanar      = 1;
    value._frame._axisY = sw::float3{ 0.0f, 0.0f, 1.0f };
    value._frame._axisZ = sw::float3{ 0.0f, 1.0f, 0.0f };
    listHandle.clear();
    value.collectHandles( 1, sw::hashed_string( "_start" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHandle.size() );
    const sw::float3 planar = listHandle[0].computeDraggedVector( sw::test::RayTestInput::makeToward( sw::float3{ 0.0f, 12.0f, 0.0f }, sw::float3{ 5.0f, 2.0f, 7.0f } ) );
    SW_EXPECT_NEAR( 4.0f, planar._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 4.0f, planar._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.0f, planar._z, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 부채꼴의 반각은 땅과 만난 자리의 각이라 90° 를 넘겨 열리고, 길이는 `ShapeRange=` 칸에 쓴다. 수평 방향은 잡은 값에서 가까운 쪽으로 돈다.
 *        결함이면 시야각을 90° 너머로 열지 못하거나 바람 방향이 0 을 지날 때 한 바퀴 튄다
 */
SW_TEST_CASE( PropertyShapeTest, SectorAndHeadingDragByTheGroundAngle )
{
    using Internal            = PropertyShapeTestInternal;
    PropertyShapeValue sector = Internal::makeValue( PropertyShapeType::Sector );
    sector._number            = 0.5f;
    sector._range             = 4.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    sector.collectHandles( 1, sw::hashed_string( "_halfAngle" ), sw::hashed_string( "_range" ), listHandle );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listHandle.size() );
    const PropertyShapeHandle* pRange = Internal::findHandle( listHandle, PropertyShapeHandleType::ConeRange, 2, 1.0f );
    const PropertyShapeHandle* pAngle = Internal::findHandle( listHandle, PropertyShapeHandleType::SectorAngle, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pRange );
    SW_REQUIRE_NOT_NULL( pAngle );
    SW_EXPECT_TRUE( pRange->_property == sw::hashed_string( "_range" ) );
    SW_EXPECT_TRUE( pAngle->_property == sw::hashed_string( "_halfAngle" ) );
    SW_EXPECT_NEAR( 7.0f, pRange->_position._z, Internal::kTolerance );
    // 원점 (1, 2, 3) 에서 옆으로 3 · 뒤로 3 — 135°.
    const sw::Ray behind = sw::test::RayTestInput::makeToward( sw::float3{ 4.0f, 10.0f, 0.0f }, sw::float3{ 4.0f, 2.0f, 0.0f } );
    SW_EXPECT_NEAR( sw::MathUtil::kPi * 0.75f, pAngle->computeDraggedNumber( behind ), Internal::kTolerance );

    PropertyShapeValue heading = Internal::makeValue( PropertyShapeType::Heading );
    heading._number            = 3.0f;
    listHandle.clear();
    heading.collectHandles( 1, sw::hashed_string( "_direction" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHandle.size() );
    // 원점에서 -X 이고 조금 -Z — atan2 는 -3 쪽이지만 잡은 3 에서 이어진 2π - 3 이다.
    const float32 x       = 1.0f + sw::MathUtil::cos( 3.0f );
    const float32 z       = 3.0f - sw::MathUtil::sin( 3.0f );
    const sw::Ray crossed = sw::test::RayTestInput::makeToward( sw::float3{ x, 10.0f, z }, sw::float3{ x, 2.0f, z } );
    SW_EXPECT_NEAR( sw::MathUtil::kTwoPi - 3.0f, listHandle[0].computeDraggedNumber( crossed ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 틀 규칙 — 씬에 놓이는 자리는 오브젝트의 위치 · 배율을 보지 않고 자리 없는 오브젝트에서도 선다. 온 크기 상자는 반으로 줄여 땅에 눕힌다.
 *        결함이면 오브젝트를 옮길 때 절대 자리가 함께 옮겨 그려지거나 풀 영역이 두 배로 그려진다
 */
SW_TEST_CASE( PropertyShapeTest, SceneOriginAndHalfSizeGroundFrames )
{
    using Internal = PropertyShapeTestInternal;
    sw::editor::PropertyShapeFrame frame{};
    frame._origin      = sw::float3{ 5.0f, 0.0f, 0.0f };
    frame._scale       = sw::float3{ 3.0f, 3.0f, 3.0f };
    frame._sceneOrigin = sw::float3{ 100.0f, 0.0f, 0.0f };

    sw::GameObject         linkOwner;
    sw::SceneLinkComponent link{ linkOwner };
    const sw::TypeInfo*    pLinkType = sw::TypeCastUtil::findStaticType<sw::SceneLinkComponent>();
    SW_REQUIRE_NOT_NULL( pLinkType );
    frame._bPlaced = false;
    sw::editor::PropertyShapeHandleSession session;
    sw::vector<PropertyShapeHandle>        listHandle;
    session.collectInstanceHandles( *pLinkType, &link, frame, 1, listHandle );
    SW_EXPECT_FALSE( listHandle.empty() );
    for ( const PropertyShapeHandle& handle : listHandle )
    {
        SW_EXPECT_TRUE( handle._type == PropertyShapeHandleType::Offset );
        SW_EXPECT_NEAR( 100.0f, handle._position._x, Internal::kTolerance ); // 저장 값 0 — 월드 원점이 옮겨진 자리
    }

    sw::GameObject        foliageOwner;
    sw::FoliageComponent  foliage{ foliageOwner };
    const sw::TypeInfo*   pFoliageType = sw::TypeCastUtil::findStaticType<sw::FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliageType );
    foliage.setRegionSize( sw::float2{ 10.0f, 20.0f } );
    frame._bPlaced = true;
    listHandle.clear();
    session.collectInstanceHandles( *pFoliageType, &foliage, frame, 1, listHandle );
    const PropertyShapeHandle* pDepth = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 1, 1.0f );
    SW_REQUIRE_NOT_NULL( pDepth );
    SW_EXPECT_TRUE( pDepth->_property == sw::hashed_string( "_regionSize" ) );
    SW_EXPECT_NEAR( 5.0f, pDepth->_position._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 10.0f, pDepth->_position._z, Internal::kTolerance ); // 온 크기 20 의 반이 월드 +Z 쪽
}

/**
 * @brief [PropertyShapeTest] 형식에 단 단위 상자(데칼) — 오브젝트 배율이 곧 크기인 상자를 그리고, 고칠 칸이 없어 손잡이는 없다. 결함이면 데칼을 골라도 투영 상자가 보이지 않는다
 */
SW_TEST_CASE( PropertyShapeTest, DecalTypeDeclaresTheUnitBox )
{
    using Internal            = PropertyShapeTestInternal;
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::DecalComponent>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pType, listDecl ).has_value() );
    SW_REQUIRE_FALSE( listDecl.empty() );
    SW_EXPECT_NULL( listDecl[0]._pProperty );

    sw::GameObject                 owner;
    const sw::DecalComponent       decal{ owner };
    sw::editor::PropertyShapeFrame frame{};
    frame._scale                   = sw::float3{ 2.0f, 4.0f, 6.0f };
    const PropertyShapeValue value = listDecl[0].makeValue( &decal, frame );
    SW_EXPECT_TRUE( value._type == PropertyShapeType::Box );
    SW_EXPECT_NEAR( 1.0f, value.getWorldVector()._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, value.getWorldVector()._z, Internal::kTolerance );

    sw::editor::PropertyShapeHandleSession session;
    sw::vector<PropertyShapeHandle>        listHandle;
    session.collectInstanceHandles( *pType, &decal, frame, 1, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
}

/**
 * @brief [PropertyShapeTest] 손잡이 옆 글은 인스펙터와 같은 이름 · 단위 · 허용 범위다. 각은 저장이 라디안이어도 도로 적는다. 결함이면 끄는 동안 값과 한계를 알 수 없거나 각이 라디안으로 보인다
 */
SW_TEST_CASE( PropertyShapeTest, HandleTextShowsValueUnitAndRange )
{
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    sw::GameObject          owner;
    sw::PointLightComponent light{ owner };
    light.setRadius( 2.5f );
    PropertyShapeHandle radius{};
    radius._property = sw::hashed_string( "_radius" );
    SW_EXPECT_EQUAL( sw::string( "Radius 2.50 m (0 ~)" ),
                     sw::editor::PropertyShapeHandleViewModel::describeHandle( sw::MutableObjectAddress{ &light }, *sw::TypeCastUtil::findStaticType<sw::PointLightComponent>(), radius, registry ) );

    sw::PhysicsShapeDesc2D shape;
    shape._localAngle = sw::Radians::fromDegrees( 90.0f );
    PropertyShapeHandle angle{};
    angle._property       = sw::hashed_string( "_localAngle" );
    angle._type           = PropertyShapeHandleType::HeadingAngle;
    const sw::string text = sw::editor::PropertyShapeHandleViewModel::describeHandle( sw::MutableObjectAddress{ &shape }, *sw::TypeCastUtil::findStaticType<sw::PhysicsShapeDesc2D>(), angle, registry );
    SW_EXPECT_TRUE( text.find( "90.00 deg" ) != sw::string::npos );

    PropertyShapeHandle gone{};
    gone._property = sw::hashed_string( "_gone" );
    SW_EXPECT_TRUE( sw::editor::PropertyShapeHandleViewModel::describeHandle( sw::MutableObjectAddress{ &shape }, *sw::TypeCastUtil::findStaticType<sw::PhysicsShapeDesc2D>(), gone, registry ).empty() );
}

/**
 * @brief [PropertyShapeTest] 손잡이 끌기는 편집 요청으로 쓴다 — 점광 반경이 끈 거리로 바뀌고, 같은 값이면 쓰지 않는다. 결함이면 끌기가 되돌리기 없이 남거나 값이 그대로다
 */
SW_TEST_CASE( PropertyShapeTest, ApplyDragWritesThroughThePropertyEditRequest )
{
    using Internal = PropertyShapeTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Lamp" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::PointLightComponent* pLight = pObject->addComponent<sw::PointLightComponent>();
    SW_REQUIRE_NOT_NULL( pLight );
    pLight->setRadius( 2.0f );

    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Sphere );
    value._frame._origin     = sw::float3{};
    value._number            = pLight->getRadius();
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( pLight->getComponentID(), sw::hashed_string( "_radius" ), sw::hashed_string{}, listHandle );
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );

    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::Ray           down     = sw::test::RayTestInput::makeToward( sw::float3{ 6.0f, 10.0f, 0.0f }, sw::float3{ 6.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::applyDrag( *pLight, *pPlusX, down, registry ) );
    SW_EXPECT_NEAR( 6.0f, pLight->getRadius(), Internal::kTolerance );
    SW_EXPECT_FALSE( PropertyShapeHandleViewModelTestAccess::applyDrag( *pLight, *pPlusX, down, registry ) );
}

/**
 * @brief [PropertyShapeTest] 원은 로컬 XY 평면의 손잡이 넷이다(Z 쪽은 없다). 결함이면 2D 빛 반경에 화면 밖(깊이) 손잡이가 선다
 */
SW_TEST_CASE( PropertyShapeTest, CircleHandlesStayInTheLocalPlane )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Circle );
    value._number            = 3.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 2, sw::hashed_string( "_outerRadius" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listHandle.size() );
    for ( const PropertyShapeHandle& handle : listHandle )
    {
        SW_EXPECT_TRUE( handle._axis < 2 );
        SW_EXPECT_NEAR( 3.0f, handle._position._z, Internal::kTolerance );
    }
}

/**
 * @brief [PropertyShapeTest] 바닥 원점 캡슐: 반지름 손잡이 넷은 가운데(바닥 + 반 높이 + 반지름) 둘레, 높이 손잡이 하나는 꼭대기이고 끈 거리에서 반지름 둘을 빼 반으로 나눈 값이 새 반 높이다.
 *        결함이면 캐릭터 캡슐의 손잡이가 발밑에 뜨거나 높이가 두 배로 바뀐다
 */
SW_TEST_CASE( PropertyShapeTest, BaseCapsuleHandlesAndHeightDrag )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Capsule );
    value._number            = 0.5f;
    value._range             = 1.0f;
    value._bBaseOrigin       = 1;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 6, sw::hashed_string( "_radius" ), sw::hashed_string( "_halfHeight" ), listHandle );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listHandle.size() );
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    SW_EXPECT_NEAR( 3.5f, pPlusX->_position._y, Internal::kTolerance ); // 바닥 y 2 + 1 + 0.5
    SW_EXPECT_NEAR( 1.5f, pPlusX->_position._x, Internal::kTolerance );

    const PropertyShapeHandle* pTop = Internal::findHandle( listHandle, PropertyShapeHandleType::CapsuleHeight, 1, 1.0f );
    SW_REQUIRE_NOT_NULL( pTop );
    SW_EXPECT_TRUE( pTop->_property == sw::hashed_string( "_halfHeight" ) );
    SW_EXPECT_NEAR( 5.0f, pTop->_position._y, Internal::kTolerance ); // 바닥 y 2 + 2 × 1.5
    SW_EXPECT_NULL( Internal::findHandle( listHandle, PropertyShapeHandleType::CapsuleHeight, 1, -1.0f ) );
    // 바닥에서 위로 4 m 를 옆(+Z)에서 본다 — (4 - 2 × 0.5) ÷ 2 = 1.5.
    const sw::Ray side = sw::test::RayTestInput::makeToward( sw::float3{ 1.0f, 6.0f, 10.0f }, sw::float3{ 1.0f, 6.0f, 3.0f } );
    SW_EXPECT_NEAR( 1.5f, pTop->computeDraggedNumber( side ), Internal::kTolerance );
    // 반지름 둘보다 낮게 끌면 원기둥이 없는 구다 — 반 높이 0.
    const sw::Ray low = sw::test::RayTestInput::makeToward( sw::float3{ 1.0f, 2.5f, 10.0f }, sw::float3{ 1.0f, 2.5f, 3.0f } );
    SW_EXPECT_NEAR( 0.0f, pTop->computeDraggedNumber( low ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 선언 선택지 — 캐릭터 캡슐은 바닥 원점(`ShapeOrigin=Base`), 오디오 존은 월드 축(`ShapeAxes=World`)이다. 결함이면 캡슐이 발밑을 가운데로 그리거나 존이 돌아간다
 */
SW_TEST_CASE( PropertyShapeTest, DeclarationParamsAreRead )
{
    const sw::TypeInfo* pCharacterType = sw::TypeCastUtil::findStaticType<sw::CharacterControllerComponent>();
    const sw::TypeInfo* pVolumeType    = sw::TypeCastUtil::findStaticType<sw::VolumeShape>();
    SW_REQUIRE_NOT_NULL( pCharacterType );
    SW_REQUIRE_NOT_NULL( pVolumeType );

    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pCharacterType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDecl.size() );
    SW_EXPECT_TRUE( listDecl[0]._type == PropertyShapeType::Capsule );
    SW_EXPECT_TRUE( listDecl[0]._origin == sw::editor::PropertyShapeOrigin::Base );
    SW_REQUIRE_NOT_NULL( listDecl[0]._pRangeProperty );
    SW_EXPECT_TRUE( listDecl[0]._pRangeProperty->_name == sw::hashed_string( "_halfHeight" ) );

    listDecl.clear();
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pVolumeType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecl.size() ); // 상자 · 구 — 어느 쪽을 그릴지는 고르는 열거(_type)가 정한다
    for ( const sw::editor::PropertyShapeHandleSession::Info& decl : listDecl )
    {
        SW_EXPECT_TRUE( decl._axes == sw::editor::PropertyShapeAxes::World );
    }
}

/**
 * @brief [PropertyShapeTest] 배율 2 의 구: 손잡이는 월드 반지름(저장 값 × 2)에 서고, 끈 월드 거리를 2 로 나눠 저장 값으로 되쓴다. 결함이면 배율이 있는 오브젝트에서 모양 · 손잡이가 물리와 어긋난다
 */
SW_TEST_CASE( PropertyShapeTest, ScaledSphereHandlesSitOnTheWorldRadiusAndWriteTheStoredValue )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Sphere );
    value._number            = 1.5f;
    value._numberScale       = 2.0f;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 1, sw::hashed_string( "_radius" ), sw::hashed_string{}, listHandle );
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    SW_EXPECT_NEAR( 4.0f, pPlusX->_position._x, Internal::kTolerance ); // 원점 x 1 + 1.5 × 2
    // 중심에서 월드 6 m — 저장 값 3.
    const sw::Ray down = sw::test::RayTestInput::makeToward( sw::float3{ 7.0f, 10.0f, 3.0f }, sw::float3{ 7.0f, 2.0f, 3.0f } );
    SW_EXPECT_NEAR( 3.0f, pPlusX->computeDraggedNumber( down ), Internal::kTolerance );

    // 배율 0 이면 끈 거리를 저장 값으로 되돌릴 수 없다 — 손잡이가 없다.
    value._numberScale = 0.0f;
    listHandle.clear();
    value.collectHandles( 1, sw::hashed_string( "_radius" ), sw::hashed_string{}, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
}

/**
 * @brief [PropertyShapeTest] 배율 2 의 바닥 캡슐: 가운데 · 꼭대기 · 둘레가 월드 크기로 서고, 반지름 · 반 높이 끌기는 각자의 배율로 나눈다. 결함이면 키운 캐릭터의 캡슐이 발밑에 작게 그려진다
 */
SW_TEST_CASE( PropertyShapeTest, ScaledBaseCapsuleHandlesAndDrags )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Capsule );
    value._number            = 0.5f;
    value._range             = 1.0f;
    value._numberScale       = 2.0f;
    value._rangeScale        = 2.0f;
    value._bBaseOrigin       = 1;
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 6, sw::hashed_string( "_radius" ), sw::hashed_string( "_halfHeight" ), listHandle );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listHandle.size() );

    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    SW_EXPECT_NEAR( 5.0f, pPlusX->_position._y, Internal::kTolerance ); // 바닥 y 2 + 월드 (2 + 1)
    SW_EXPECT_NEAR( 2.0f, pPlusX->_position._x, Internal::kTolerance ); // 원점 x 1 + 월드 반지름 1
    // 가운데에서 +X 로 월드 3 m — 저장 반지름 1.5.
    const sw::Ray radiusRay = sw::test::RayTestInput::makeToward( sw::float3{ 4.0f, 5.0f, 10.0f }, sw::float3{ 4.0f, 5.0f, 3.0f } );
    SW_EXPECT_NEAR( 1.5f, pPlusX->computeDraggedNumber( radiusRay ), Internal::kTolerance );

    const PropertyShapeHandle* pTop = Internal::findHandle( listHandle, PropertyShapeHandleType::CapsuleHeight, 1, 1.0f );
    SW_REQUIRE_NOT_NULL( pTop );
    SW_EXPECT_NEAR( 8.0f, pTop->_position._y, Internal::kTolerance ); // 바닥 y 2 + 2 × 월드 3
    // 바닥에서 위로 월드 8 m — 월드 반 높이 (8 - 2 × 1) ÷ 2 = 3, 저장 값 1.5.
    const sw::Ray heightRay = sw::test::RayTestInput::makeToward( sw::float3{ 1.0f, 10.0f, 10.0f }, sw::float3{ 1.0f, 10.0f, 3.0f } );
    SW_EXPECT_NEAR( 1.5f, pTop->computeDraggedNumber( heightRay ), Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 캐릭터 캡슐의 배율 규칙은 물리(`makeScaledShape`)와 같다 — 반지름은 max(X, Z), 반 높이는 Y. 결함이면 늘인 캐릭터의 그린 캡슐과 물리 캡슐이 다르다
 */
SW_TEST_CASE( PropertyShapeTest, CharacterCapsuleUsesThePhysicsScaleRule )
{
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::CharacterControllerComponent>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDecl.size() );
    SW_EXPECT_TRUE( listDecl[0]._scaleRule == sw::editor::PropertyShapeScaleRule::Physics );

    sw::GameObject componentOwner;
    const sw::CharacterControllerComponent component{ componentOwner };
    sw::editor::PropertyShapeFrame         frame{};
    frame._scale                   = sw::float3{ 2.0f, 3.0f, 4.0f };
    const PropertyShapeValue value = listDecl[0].makeValue( &component, frame );
    SW_EXPECT_NEAR( 4.0f, value._numberScale, PropertyShapeTestInternal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, value._rangeScale, PropertyShapeTestInternal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 원기둥은 옆(±X · ±Z) 반지름 손잡이 넷과 위아래(±Y) 반 높이 손잡이 둘을 두고, 옆에서 끌면 float3 의 x 만, 위에서 끌면 y 만 바뀐다. 결함이면 Z 쪽 손잡이가 z 를 쓴다
 */
SW_TEST_CASE( PropertyShapeTest, CylinderHandlesWriteRadiusToXAndHalfHeightToY )
{
    using Internal           = PropertyShapeTestInternal;
    PropertyShapeValue value = Internal::makeValue( PropertyShapeType::Cylinder );
    value._vector            = sw::float3{ 0.5f, 1.5f, 9.0f };
    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 7, sw::hashed_string( "_halfExtents" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listHandle.size() );

    const PropertyShapeHandle* pPlusZ = Internal::findHandle( listHandle, PropertyShapeHandleType::CylinderRadius, 2, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusZ );
    SW_EXPECT_NEAR( 3.5f, pPlusZ->_position._z, Internal::kTolerance ); // 원점 z 3 + 반지름 0.5
    // 옆(+X)에서 축 +Z 를 따라 z 5 자리를 본다 — 반지름 2, 반 높이 · z 는 그대로.
    const sw::float3 radiusDragged = pPlusZ->computeDraggedVector( sw::test::RayTestInput::makeToward( sw::float3{ 10.0f, 2.0f, 5.0f }, sw::float3{ 1.0f, 2.0f, 5.0f } ) );
    SW_EXPECT_NEAR( 2.0f, radiusDragged._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.5f, radiusDragged._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 9.0f, radiusDragged._z, Internal::kTolerance );

    const PropertyShapeHandle* pTop = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 1, 1.0f );
    SW_REQUIRE_NOT_NULL( pTop );
    SW_EXPECT_NEAR( 3.5f, pTop->_position._y, Internal::kTolerance ); // 원점 y 2 + 반 높이 1.5
    const sw::float3 heightDragged = pTop->computeDraggedVector( sw::test::RayTestInput::makeToward( sw::float3{ 1.0f, 5.0f, 10.0f }, sw::float3{ 1.0f, 5.0f, 3.0f } ) );
    SW_EXPECT_NEAR( 0.5f, heightDragged._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, heightDragged._y, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 물리 셰이프 형식의 선언 — 반 크기는 상자, 반지름은 구 · 캡슐이고 셋 다 `_type` 이 고르며 바디 기준 위치 · 회전과 물리 배율을 쓴다.
 *        볼록 껍질 · 삼각 메시는 적지 않은 열거자라 그리지 않는다. 결함이면 강체 셰이프가 씬 뷰에서 손잡이를 잃거나 메시 셰이프에 상자가 그려진다
 */
SW_TEST_CASE( PropertyShapeTest, PhysicsShapeDeclaresBoxSphereAndCapsuleBySelector )
{
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::PhysicsShapeDesc3D>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecl.size() );
    for ( const sw::editor::PropertyShapeHandleSession::Info& decl : listDecl )
    {
        SW_REQUIRE_NOT_NULL( decl._pSelectorProperty );
        SW_REQUIRE_NOT_NULL( decl._pCenterProperty );
        SW_REQUIRE_NOT_NULL( decl._pRotationProperty );
        SW_EXPECT_TRUE( decl._scaleRule == sw::editor::PropertyShapeScaleRule::Physics );
    }
    const sw::editor::PropertyShapeHandleSession::Info& radius = listDecl[1];
    SW_REQUIRE_NOT_NULL( radius._pRangeProperty );
    SW_EXPECT_TRUE( radius._pRangeProperty->_name == sw::hashed_string( "_halfHeight" ) );

    sw::PhysicsShapeDesc3D shape;
    shape._type = sw::PhysicsShapeType3D::Capsule;
    SW_EXPECT_FALSE( listDecl[0].findSelectedType( &shape ).has_value() );
    SW_EXPECT_TRUE( radius.findSelectedType( &shape ) == PropertyShapeType::Capsule );
    shape._type = sw::PhysicsShapeType3D::ConvexHull;
    SW_EXPECT_FALSE( listDecl[0].findSelectedType( &shape ).has_value() );
    SW_EXPECT_FALSE( radius.findSelectedType( &shape ).has_value() );
}

/**
 * @brief [PropertyShapeTest] 구조체 시퀀스 원소의 손잡이 — 래그돌 바디의 셰이프마다 (시퀀스, 자리, 필드)를 든 손잡이가 서고, 바디 기준 위치 · 회전으로 옮겨진다.
 *        끌기는 그 원소의 필드만 쓰고 사라진 원소에는 쓰지 않는다. 결함이면 둘째 셰이프를 끌 때 첫 셰이프가 바뀌거나 돌린 셰이프의 손잡이가 축에서 벗어난다
 */
SW_TEST_CASE( PropertyShapeTest, SequenceElementHandlesCarryTheirPathAndWriteOnlyThatElement )
{
    using Internal = PropertyShapeTestInternal;
    sw::PhysicsAssetBodyDef body;
    body._listShape.resize( 3 );
    body._listShape[0]._type          = sw::PhysicsShapeType3D::Box;
    body._listShape[0]._halfExtents   = sw::float3{ 0.5f, 0.5f, 0.5f };
    body._listShape[1]._type          = sw::PhysicsShapeType3D::ConvexHull;
    body._listShape[2]._type          = sw::PhysicsShapeType3D::Box;
    body._listShape[2]._halfExtents   = sw::float3{ 1.0f, 1.0f, 1.0f };
    body._listShape[2]._localPosition = sw::float3{ 0.0f, 2.0f, 0.0f };
    body._listShape[2]._localRotation = sw::float3{ 0.0f, sw::MathUtil::kPi * 0.5f, 0.0f }; // 요 90°

    const sw::TypeInfo* pBodyType = sw::PhysicsAssetBodyDef::StaticType();
    SW_REQUIRE_NOT_NULL( pBodyType );
    sw::editor::PropertyShapeHandleSession session;
    sw::vector<PropertyShapeHandle>        listHandle;
    session.collectInstanceHandles( *pBodyType, &body, sw::editor::PropertyShapeFrame{}, 9, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 12 }, listHandle.size() ); // 상자 둘 × 6, 볼록 껍질은 없다
    for ( const PropertyShapeHandle& handle : listHandle )
    {
        SW_EXPECT_TRUE( handle._listProperty == sw::hashed_string( "_listShape" ) );
        SW_EXPECT_TRUE( handle._property == sw::hashed_string( "_halfExtents" ) );
        SW_EXPECT_TRUE( handle._listIndex == 0 || handle._listIndex == 2 );
        SW_EXPECT_TRUE( handle.getRootProperty() == sw::hashed_string( "_listShape" ) );
    }
    const PropertyShapeHandle& turned = listHandle[6]; // 둘째 상자의 +X — 요 90° 라 수평으로 돌고, 원점은 바디 기준 위치(0, 2, 0)다
    SW_EXPECT_EQUAL( uint32{ 2 }, turned._listIndex );
    SW_EXPECT_NEAR( 2.0f, turned._center._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.0f, turned._direction._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, sw::MathUtil::abs( turned._direction._z ), Internal::kTolerance );
    SW_EXPECT_FALSE( listHandle[0].isSameHandle( turned ) );

    // 첫 상자의 +X 를 x 2 자리로 위에서 끈다.
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    SW_EXPECT_EQUAL( uint32{ 0 }, pPlusX->_listIndex );
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::Ray           down     = sw::test::RayTestInput::makeToward( sw::float3{ 2.0f, 10.0f, 0.0f }, sw::float3{ 2.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( sw::editor::PropertyShapeHandleViewModel::applyDragTo( sw::MutableObjectAddress{ &body }, *pBodyType, *pPlusX, down, registry ) );
    SW_EXPECT_NEAR( 2.0f, body._listShape[0]._halfExtents._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 0.5f, body._listShape[0]._halfExtents._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, body._listShape[2]._halfExtents._x, Internal::kTolerance );

    PropertyShapeHandle gone = *pPlusX;
    gone._listIndex          = 7;
    SW_EXPECT_FALSE( sw::editor::PropertyShapeHandleViewModel::applyDragTo( sw::MutableObjectAddress{ &body }, *pBodyType, gone, down, registry ) );
}

/**
 * @brief [PropertyShapeTest] 타입마다 모아 둔 선언은 타입 표 세대가 바뀌면 버린다 — 옛 세대에 빈 선언을 심어 두어도 손잡이는 다시 모은 선언으로 선다.
 *        결함이면 핫 리로드 전에 모은 선언(옛 프로퍼티 포인터 · 옛 메타)을 계속 써 손잡이가 없거나 지워진 프로퍼티를 가리킨다
 */
SW_TEST_CASE( PropertyShapeTest, DeclarationCacheIsDroppedWhenTheTypeTableChanges )
{
    sw::PhysicsAssetBodyDef body;
    body._listShape.resize( 1 );
    body._listShape[0]._type        = sw::PhysicsShapeType3D::Box;
    body._listShape[0]._halfExtents = sw::float3{ 0.5f, 0.5f, 0.5f };
    const sw::TypeInfo* pBodyType   = sw::PhysicsAssetBodyDef::StaticType();
    SW_REQUIRE_NOT_NULL( pBodyType );

    sw::editor::PropertyShapeHandleSession session;
    sw::vector<PropertyShapeHandle>        listHandle;
    session.collectInstanceHandles( *pBodyType, &body, sw::editor::PropertyShapeFrame{}, 9, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listHandle.size() );
    SW_REQUIRE_FALSE( session._mapDeclaration.empty() );

    // 같은 세대에서는 모아 둔 선언을 쓴다 — 모든 타입에 빈 선언을 심으면 손잡이가 없다.
    for ( auto& entry : session._mapDeclaration )
    {
        entry.second.clear();
    }
    listHandle.clear();
    session.collectInstanceHandles( *pBodyType, &body, sw::editor::PropertyShapeFrame{}, 9, listHandle );
    SW_EXPECT_EQUAL( size_t{ 0 }, listHandle.size() );

    // 세대가 다르면 심은 선언을 버리고 메타데이터에서 다시 모은다.
    session._declarationGeneration = sw::TypeRegistry::getGeneration() + 1;
    listHandle.clear();
    session.collectInstanceHandles( *pBodyType, &body, sw::editor::PropertyShapeFrame{}, 9, listHandle );
    SW_EXPECT_EQUAL( size_t{ 6 }, listHandle.size() );
}

/**
 * @brief [PropertyShapeTest] 그릴 오브젝트 목록은 모양 선언이 있는 선택만 담고, 컴포넌트를 붙이거나 선택 차례가 바뀌면 다시 모은다.
 *        결함이면 빛을 붙인 오브젝트의 모양이 다시 고를 때까지 보이지 않거나, 선택에서 뺀 오브젝트의 모양이 남는다
 */
SW_TEST_CASE( PropertyShapeTest, ShapeOwnersFollowTheStructureAndTheSelection )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pLight = manager.createGameObject( sw::hashed_string( "Light" ) );
    sw::GameObject*       pPlain = manager.createGameObject( sw::hashed_string( "Plain" ) );
    SW_REQUIRE_NOT_NULL( pLight );
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_REQUIRE_NOT_NULL( pLight->addComponent<sw::PointLightComponent>() );
    sw::vector<sw::GameObjectHandle> listSelected{ pPlain->getHandle(), pLight->getHandle() };

    sw::editor::PropertyShapeHandleSession  session;
    const sw::vector<sw::GameObjectHandle>& listOwner = session.collectShapeOwners( manager, listSelected, 1 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listOwner.size() );
    SW_EXPECT_TRUE( listOwner[0] == pLight->getHandle() );

    // 컴포넌트를 붙이면 구조 세대가 올라 선택 차례가 그대로여도 다시 모은다. 순서는 선택 차례다.
    SW_REQUIRE_NOT_NULL( pPlain->addComponent<sw::SpotLightComponent>() );
    (void)session.collectShapeOwners( manager, listSelected, 1 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listOwner.size() );
    SW_EXPECT_TRUE( listOwner[0] == pPlain->getHandle() );

    listSelected.erase( listSelected.begin() );
    (void)session.collectShapeOwners( manager, listSelected, 2 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listOwner.size() );
    SW_EXPECT_TRUE( listOwner[0] == pLight->getHandle() );
}

/**
 * @brief [PropertyShapeTest] 구조체 칸 하나의 손잡이 — 리버브 존의 볼륨 모양(`_volume`)은 고른 종류(상자)의 손잡이만 서고, 끌기는 그 칸의 필드를 쓴다.
 *        결함이면 구조체 칸 안의 선언을 보지 못해 볼륨에 손잡이가 없거나, 끌기가 컴포넌트 깊이 0 에서 같은 이름을 찾다 실패한다
 */
SW_TEST_CASE( PropertyShapeTest, StructFieldHandlesWriteIntoTheField )
{
    using Internal = PropertyShapeTestInternal;
    sw::GameObject zoneOwner;
    sw::AudioReverbZoneComponent zone{ zoneOwner };
    zone.setVolume( sw::VolumeShape::makeBox( sw::float3{ 1.0f, 1.0f, 1.0f } ), 0.0f, 1.0f, 0.0f );
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::editor::PropertyShapeHandleSession session;
    sw::vector<PropertyShapeHandle>        listHandle;
    session.collectInstanceHandles( *pType, &zone, sw::editor::PropertyShapeFrame{}, 9, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listHandle.size() ); // 상자 손잡이 여섯 — 구 반지름은 고르지 않은 종류라 없다
    for ( const PropertyShapeHandle& handle : listHandle )
    {
        SW_EXPECT_TRUE( handle._listProperty == sw::hashed_string( "_volume" ) );
        SW_EXPECT_TRUE( handle._property == sw::hashed_string( "_halfExtents" ) );
    }

    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::Ray           down     = sw::test::RayTestInput::makeToward( sw::float3{ 2.0f, 10.0f, 0.0f }, sw::float3{ 2.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( sw::editor::PropertyShapeHandleViewModel::applyDragTo( sw::MutableObjectAddress{ &zone }, *pType, *pPlusX, down, registry ) );
    SW_EXPECT_NEAR( 2.0f, zone.getVolume()._halfExtents._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, zone.getVolume()._halfExtents._y, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 2D 셰이프 — float2 반 크기는 XY 사각형(손잡이 넷, Z 없음)이고 원점은 float2 위치, 틀은 `_localAngle` 로 XY 평면에서 돈다.
 *        끌기는 float2 로 되쓴다. 결함이면 2D 상자가 Z 손잡이를 세우거나 회전 · 오프셋 없이 그려지거나 float3 로 써 다음 칸을 덮는다
 */
SW_TEST_CASE( PropertyShapeTest, PlanarShapeUsesFloat2ValueCenterAndAngle )
{
    using Internal            = PropertyShapeTestInternal;
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::PhysicsShapeDesc2D>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecl.size() );
    SW_EXPECT_TRUE( listDecl[0]._scaleRule == sw::editor::PropertyShapeScaleRule::Physics2D );

    sw::PhysicsShapeDesc2D shape;
    shape._type                    = sw::PhysicsShapeType2D::Box;
    shape._halfExtents             = sw::float2{ 1.0f, 2.0f };
    shape._localPosition           = sw::float2{ 3.0f, 0.0f };
    shape._localAngle              = sw::Radians::fromRadians( sw::MathUtil::kPi * 0.5f ); // X 가 Y 쪽으로 돈다
    const PropertyShapeValue value = listDecl[0].makeValue( &shape, sw::editor::PropertyShapeFrame{} );
    SW_EXPECT_EQUAL( uint8{ 1 }, value._bPlanar );
    SW_EXPECT_NEAR( 3.0f, value._frame._origin._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, value._frame._axisX._y, Internal::kTolerance );
    SW_EXPECT_NEAR( -1.0f, value._frame._axisY._x, Internal::kTolerance );

    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 4, sw::hashed_string( "_halfExtents" ), sw::hashed_string{}, listHandle );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listHandle.size() );
    sw::editor::EditorVisualizerDrawList drawList;
    value.addLines( sw::editor::EditorVisualizerLine{}, drawList );
    SW_EXPECT_EQUAL( size_t{ 4 }, drawList._listLine.size() ); // 사각형 한 바퀴

    // 돈 +X 손잡이(월드 +Y 쪽)를 y 5 자리로 앞(+Z)에서 끈다 — 새 반 크기 x 5, y 는 그대로.
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::BoxExtent, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    const sw::Ray           front    = sw::test::RayTestInput::makeToward( sw::float3{ 3.0f, 5.0f, 10.0f }, sw::float3{ 3.0f, 5.0f, 0.0f } );
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    SW_EXPECT_TRUE( sw::editor::PropertyShapeHandleViewModel::applyDragTo( sw::MutableObjectAddress{ &shape }, *pType, *pPlusX, front, registry ) );
    SW_EXPECT_NEAR( 5.0f, shape._halfExtents._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 2.0f, shape._halfExtents._y, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 숫자 모양을 float3 칸에 달면 그 x 를 쓴다(지역 볼륨의 구 반지름 = `_halfExtents.x`) — 읽기도 끌기도 x 만이고 y · z 는 지킨다.
 *        결함이면 구로 고른 존의 손잡이가 반 크기 전체를 덮어 원기둥 높이가 사라진다
 */
SW_TEST_CASE( PropertyShapeTest, NumberShapeOnAVectorUsesItsX )
{
    using Internal            = PropertyShapeTestInternal;
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::NavMeshObstacleComponent>();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pProp = pType->findProperty( sw::hashed_string( "_halfExtents" ) );
    SW_REQUIRE_NOT_NULL( pProp );
    sw::editor::PropertyShapeHandleSession::Info decl{};
    decl._pProperty = pProp;
    decl._type      = PropertyShapeType::Sphere;

    sw::GameObject componentOwner;
    sw::NavMeshObstacleComponent component{ componentOwner };
    component.setHalfExtents( sw::float3{ 2.0f, 3.0f, 4.0f } );
    const PropertyShapeValue value = decl.makeValue( &component, sw::editor::PropertyShapeFrame{} );
    SW_EXPECT_NEAR( 2.0f, value._number, Internal::kTolerance );

    sw::vector<PropertyShapeHandle> listHandle;
    value.collectHandles( 1, pProp->_name, sw::hashed_string{}, listHandle );
    const PropertyShapeHandle* pPlusX = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 0, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusX );
    const sw::Ray           down     = sw::test::RayTestInput::makeToward( sw::float3{ 6.0f, 10.0f, 0.0f }, sw::float3{ 6.0f, 0.0f, 0.0f } );
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    SW_EXPECT_TRUE( sw::editor::PropertyShapeHandleViewModel::applyDragTo( sw::MutableObjectAddress{ &component }, *pType, *pPlusX, down, registry ) );
    SW_EXPECT_NEAR( 6.0f, component.getHalfExtents()._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.0f, component.getHalfExtents()._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 4.0f, component.getHalfExtents()._z, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 월드 행렬 그대로(Transform) 늘인 구 · 원기둥 — 손잡이는 각 축 끝(반지름 × 그 축 배율)에 서고, 끈 거리를 그 축 배율로 나눠 반지름으로 되쓴다.
 *        결함이면 늘인 존의 모양이 로컬 공간 판정(타원)과 달리 원으로 그려지거나, Z 쪽에서 끈 반지름이 X 배율로 나뉜다
 */
SW_TEST_CASE( PropertyShapeTest, TransformScaledSphereAndCylinderAreEllipses )
{
    using Internal            = PropertyShapeTestInternal;
    PropertyShapeValue sphere = Internal::makeValue( PropertyShapeType::Sphere );
    sphere._number            = 1.0f;
    sphere._axisScale         = sw::float3{ 1.0f, 2.0f, 3.0f };
    sw::vector<PropertyShapeHandle> listHandle;
    sphere.collectHandles( 1, sw::hashed_string( "_halfExtents" ), sw::hashed_string{}, listHandle );
    const PropertyShapeHandle* pPlusY = Internal::findHandle( listHandle, PropertyShapeHandleType::Radius, 1, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusY );
    SW_EXPECT_NEAR( 4.0f, pPlusY->_position._y, Internal::kTolerance ); // 원점 y 2 + 1 × 2
    // 축 +Y 위 y 2 + 6 을 옆(+X)에서 본다 — 월드 6 ÷ 배율 2 = 반지름 3.
    SW_EXPECT_NEAR( 3.0f, pPlusY->computeDraggedNumber( sw::test::RayTestInput::makeToward( sw::float3{ 10.0f, 8.0f, 3.0f }, sw::float3{ 1.0f, 8.0f, 3.0f } ) ), Internal::kTolerance );

    PropertyShapeValue cylinder = Internal::makeValue( PropertyShapeType::Cylinder );
    cylinder._vector            = sw::float3{ 1.0f, 1.0f, 0.0f };
    cylinder._axisScale         = sw::float3{ 2.0f, 1.0f, 3.0f };
    listHandle.clear();
    cylinder.collectHandles( 1, sw::hashed_string( "_halfExtents" ), sw::hashed_string{}, listHandle );
    const PropertyShapeHandle* pPlusZ = Internal::findHandle( listHandle, PropertyShapeHandleType::CylinderRadius, 2, 1.0f );
    SW_REQUIRE_NOT_NULL( pPlusZ );
    SW_EXPECT_NEAR( 6.0f, pPlusZ->_position._z, Internal::kTolerance ); // 원점 z 3 + 1 × 3
    // 축 +Z 위 z 3 + 6 을 옆(+X)에서 본다 — 월드 6 ÷ 배율 3 = 반지름 2(x 에 쓴다).
    const sw::float3 dragged = pPlusZ->computeDraggedVector( sw::test::RayTestInput::makeToward( sw::float3{ 10.0f, 2.0f, 9.0f }, sw::float3{ 1.0f, 2.0f, 9.0f } ) );
    SW_EXPECT_NEAR( 2.0f, dragged._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, dragged._y, Internal::kTolerance );

    sw::editor::EditorVisualizerDrawList drawList;
    sphere.addLines( sw::editor::EditorVisualizerLine{}, drawList );
    SW_REQUIRE_TRUE( drawList._listLine.empty() == false );
    float32 highestY = 0.0f; // XY 타원의 위 끝은 y 2 + 2
    for ( const sw::editor::EditorVisualizerLine& line : drawList._listLine )
    {
        highestY = sw::MathUtil::max( highestY, sw::MathUtil::max( line._from._y, line._to._y ) );
    }
    SW_EXPECT_NEAR( 4.0f, highestY, Internal::kTolerance );
}

/**
 * @brief [PropertyShapeTest] 내비 장애물 — 반 크기 하나를 `_shape` 열거가 상자 · 원기둥으로 고르고, 원점은 `_center` 를 월드 행렬로 옮긴 자리, 틀은 요만 돈다.
 *        결함이면 원기둥 장애물이 상자로 그려지거나, 오프셋 없이 발밑에 그려지거나, 기운 오브젝트에서 Detour 와 다른 축으로 그려진다
 */
SW_TEST_CASE( PropertyShapeTest, NavObstacleShapeFollowsSelectorCenterAndYaw )
{
    using Internal            = PropertyShapeTestInternal;
    const sw::TypeInfo* pType = sw::TypeCastUtil::findStaticType<sw::NavMeshObstacleComponent>();
    SW_REQUIRE_NOT_NULL( pType );
    sw::vector<sw::editor::PropertyShapeHandleSession::Info> listDecl;
    SW_REQUIRE_TRUE( sw::editor::PropertyShapeHandleSession::Info::collect( *pType, listDecl ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDecl.size() );
    const sw::editor::PropertyShapeHandleSession::Info& decl = listDecl[0];
    SW_EXPECT_TRUE( decl._axes == sw::editor::PropertyShapeAxes::Yaw );
    SW_REQUIRE_NOT_NULL( decl._pSelectorProperty );
    SW_REQUIRE_NOT_NULL( decl._pCenterProperty );

    sw::GameObject componentOwner;
    sw::NavMeshObstacleComponent component{ componentOwner };
    component.setHalfExtents( sw::float3{ 1.0f, 2.0f, 3.0f } );
    component.setCenter( sw::float3{ 0.0f, 1.0f, 0.0f } );
    // 요 90°(+X → -Z) 에 앞으로 기운(롤) 틀 — 축은 회전 행렬의 행이다. 배율 2.
    sw::editor::PropertyShapeFrame frame{};
    frame._origin = sw::float3{ 10.0f, 0.0f, 0.0f };
    frame._axisX  = sw::float3{ 0.0f, 0.0f, -1.0f };
    frame._axisY  = sw::float3{ 0.6f, 0.8f, 0.0f };
    frame._axisZ  = sw::float3{ 0.8f, -0.6f, 0.0f };
    frame._scale  = sw::float3{ 2.0f, 2.0f, 2.0f };

    component.setShape( sw::NavObstacleShape::Box );
    const PropertyShapeValue box = decl.makeValue( &component, frame );
    SW_EXPECT_TRUE( box._type == PropertyShapeType::Box );
    // 원점: 원래 축 Y(기운) × 오프셋 1 × 배율 2 — `float3::transform( _center, world )` 와 같은 점.
    SW_EXPECT_NEAR( 11.2f, box._frame._origin._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.6f, box._frame._origin._y, Internal::kTolerance );
    // 요 틀: X 는 수평으로 눕힌 원래 X, Y 는 월드 위.
    SW_EXPECT_NEAR( -1.0f, box._frame._axisX._z, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, box._frame._axisY._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, box._frame._axisZ._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 2.0f, box._vectorScale._z, Internal::kTolerance );

    component.setShape( sw::NavObstacleShape::Cylinder );
    const PropertyShapeValue cylinder = decl.makeValue( &component, frame );
    SW_EXPECT_TRUE( cylinder._type == PropertyShapeType::Cylinder );
    SW_EXPECT_NEAR( 2.0f, cylinder.getWorldVector()._x, Internal::kTolerance ); // 반지름 1 × max(X, Z) 배율 2
    SW_EXPECT_NEAR( 4.0f, cylinder.getWorldVector()._y, Internal::kTolerance ); // 반 높이 2 × Y 배율 2
}

/**
 * @brief [PropertyShapeTest] 끌기를 마칠 때 값이 바뀌었는데 기록할 수 없으면(스냅샷이 비었거나, 끄는 중 편집이 막혔거나, 커밋 없는 놓기) `Lost` 다.
 *        결함이면 값은 바뀐 채 되돌리기도 오류도 없이 조용히 넘어간다
 */
SW_TEST_CASE( PropertyShapeTest, ChangedDragThatCannotBeRecordedIsLost )
{
    using sw::editor::PropertyShapeDragResult;
    using sw::editor::PropertyShapeHandleViewModel;
    using Route = sw::editor::EditorSceneEditRoute;
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( true, true, true, Route::Record, true ) == PropertyShapeDragResult::Record );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( true, true, false, Route::Record, true ) == PropertyShapeDragResult::Lost );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( true, true, true, Route::Refused, true ) == PropertyShapeDragResult::Lost );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( true, true, true, Route::PlayCopy, true ) == PropertyShapeDragResult::Lost ); // 끄는 중에 플레이가 시작됐다
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( false, true, true, Route::Refused, true ) == PropertyShapeDragResult::Lost );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( true, false, true, Route::Record, true ) == PropertyShapeDragResult::None );
    SW_EXPECT_TRUE( PropertyShapeHandleViewModelTestAccess::computeDragResult( false, true, true, Route::Record, false ) == PropertyShapeDragResult::None );
}

SW_TEST_FILE_END()
