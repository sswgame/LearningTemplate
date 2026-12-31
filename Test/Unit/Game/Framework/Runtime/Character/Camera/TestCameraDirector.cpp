// CameraDirectorTest — 디렉터의 후처리 덧칠(출처마다 하나, 가중치로 섞음, 0 이면 뺌). 지역의 화면 반응(TagPostProcessComponent)이 이 길을 쓴다(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirector.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCameraDirector )

using namespace sw;

/** @brief 후처리 덧칠 목록을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽는 테스트 창구입니다. */
struct CameraDirectorTestAccess
{
    static constexpr const utf8* kOverlayListField = "_listPostProcessOverlay";

    static uint32 getPostProcessOverlayCount( const CameraDirector& director )
    {
        return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<CameraDirector::PostProcessOverlay>>( director, kOverlayListField ).size() );
    }
};

/** @brief [CameraDirectorTest] 원테이크: 길이를 주면 컷 전환이 블렌드가 되고 컷 신호가 서지 않는다 */
SW_TEST_CASE( CameraDirectorTest, OneTakeBlendReplacesCuts )
{
    CameraDirector director;
    BlendCurveDef  cut;
    cut._curve = BlendCurve::Cut;
    director.activatePreset( CameraPresetDef{}, cut );
    const CameraTarget target{};
    director.step( 1.0f / 60.0f, target );
    director.consumeCut();

    director.setOneTakeBlend( Duration::fromSeconds( 0.5 ) );
    director.activatePreset( CameraPresetDef{}, cut );
    SW_EXPECT_TRUE( director.isBlending() );
    director.step( 1.0f / 60.0f, target );
    SW_EXPECT_FALSE( director.consumeCut() );
}

/** @brief [CameraDirectorTest] 후처리 덧칠: 가중치만큼 섞인 포즈의 후처리 위에 얹고, 같은 출처는 바꾸며, 가중치 0 이면 빠져 프리셋 값으로 돌아온다 */
SW_TEST_CASE( CameraDirectorTest, PostProcessOverlayBlendsByWeight )
{
    CameraDirector director;
    BlendCurveDef  cut;
    cut._curve = BlendCurve::Cut;
    director.activatePreset( CameraPresetDef{}, cut );
    const CameraTarget target{};
    SW_EXPECT_NEAR( 0.0f, director.step( 1.0f / 60.0f, target )._postProcess._vignetteIntensity, 1.0e-6f ); // 프리셋은 중립

    PostProcessSettings look;
    look._vignetteIntensity   = 0.8f;
    look._saturation          = 0.2f;
    const ComponentHandle gas = ComponentHandle::makeOwned( 7, 1 );
    director.setPostProcessOverlay( gas, look, 0.5f );
    SW_EXPECT_EQUAL( 1u, CameraDirectorTestAccess::getPostProcessOverlayCount( director ) );
    const CameraPose& half = director.step( 1.0f / 60.0f, target );
    SW_EXPECT_NEAR( 0.4f, half._postProcess._vignetteIntensity, 1.0e-5f );
    SW_EXPECT_NEAR( 0.6f, half._postProcess._saturation, 1.0e-5f ); // 1 → 0.2 의 절반

    director.setPostProcessOverlay( gas, look, 2.0f ); // 같은 출처는 바꾸고, 가중치는 1 로 자른다
    SW_EXPECT_EQUAL( 1u, CameraDirectorTestAccess::getPostProcessOverlayCount( director ) );
    SW_EXPECT_NEAR( 0.8f, director.step( 1.0f / 60.0f, target )._postProcess._vignetteIntensity, 1.0e-5f );

    // 한 오브젝트의 다른 컴포넌트가 프레임마다 가중치 0 을 적어도 이 덧칠은 남는다
    director.setPostProcessOverlay( ComponentHandle::makeOwned( 7, 2 ), look, 0.0f );
    SW_EXPECT_EQUAL( 1u, CameraDirectorTestAccess::getPostProcessOverlayCount( director ) );

    director.setPostProcessOverlay( gas, look, 0.0f );
    SW_EXPECT_EQUAL( 0u, CameraDirectorTestAccess::getPostProcessOverlayCount( director ) );
    SW_EXPECT_NEAR( 0.0f, director.step( 1.0f / 60.0f, target )._postProcess._vignetteIntensity, 1.0e-6f );
}

/** @brief [CameraDirectorTest] 후처리 머티리얼을 든 덧칠 뒤에 머티리얼 없는 덧칠을 걸어도 앞 것이 남는다(더하기만 — 렌즈 피 위의 섬광) */
SW_TEST_CASE( CameraDirectorTest, PostProcessOverlayKeepsOtherBlendables )
{
    CameraDirector director;
    BlendCurveDef  cut;
    cut._curve = BlendCurve::Cut;
    director.activatePreset( CameraPresetDef{}, cut );
    PostProcessSettings    blood;
    PostProcessBlendable entry;
    entry._materialPath = AssetRef<Material>( "engine/materials/post_process/lens_blood.material" );
    entry._weight       = 1.0f;
    blood._listBlendable.push_back( entry );
    director.setPostProcessOverlay( ComponentHandle::makeOwned( 1, 1 ), blood, 1.0f );
    director.setPostProcessOverlay( ComponentHandle::makeOwned( 2, 1 ), PostProcessSettings{}, 1.0f );

    const CameraPose& pose = director.step( 1.0f / 60.0f, CameraTarget{} );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pose._postProcess._listBlendable.size() );
    SW_EXPECT_NEAR( 1.0f, pose._postProcess._listBlendable[0]._weight, 1.0e-5f );
}

namespace CameraDirectorTestUtil
{
    /** @brief 블렌드로 넘어가는 프리셋 둘(기본 블렌드 0.5 초) — 엔진 예시 카탈로그(`engine/cameras/default.cameras.xml`)에서 옮겼다. */
    constexpr const utf8* kCatalogXML = R"(<CameraPresetCatalog>
    <DefaultBlend curve="SmoothStep" duration="0.5"/>
    <Preset id="orbit">
        <View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/>
        <Lens fieldOfViewY="45.000104" nearPlane="0.1" farPlane="500"/>
        <Damping><position stiffness="100"/><orientation stiffness="400" dampingRatio="1.5"/></Damping>
    </Preset>
    <Preset id="follow">
        <View mode="Follow" pitch="15.000035" yaw="0" distance="6" offset="0,1.6,0"/>
        <Lens fieldOfViewY="60.00014" nearPlane="0.1" farPlane="500"/>
        <Damping><position stiffness="64" dampingRatio="0.8"/><orientation stiffness="180"/></Damping>
    </Preset>
</CameraPresetCatalog>)";
    constexpr float32     kStep       = 1.0f / 60.0f;
} // namespace CameraDirectorTestUtil

/**
 * @brief [CameraDirectorTest] 상태 왕복: 블렌드 중인 스택(층 · 진행 · 감쇠 포즈)을 쓰고 읽으면 다음 프레임 포즈가 같고, 잘린 바이트는 거절해 지금 상태를 둔다
 * @details 카메라 디렉터 컴포넌트의 세이브 · 핫 리로드 계약(`CameraDirectorComponent::serializeState`)이 이 본문(`CameraDirector::serializeState`)을 부른다.
 */
SW_TEST_CASE( CameraDirectorTest, StateRoundTripKeepsTheBlendStack )
{
    namespace Util = CameraDirectorTestUtil;
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::kCatalogXML, "test.cameras.xml" ) );

    CameraTarget target{};
    target._focus = float3{ 1.0f, 0.0f, 2.0f };
    CameraDirector director;
    SW_REQUIRE_TRUE( director.activatePreset( catalog, hashed_string( "orbit" ) ) );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        (void)director.step( Util::kStep, target );
    }
    SW_REQUIRE_TRUE( director.activatePreset( catalog, hashed_string( "follow" ) ) );
    for ( uint32 frame = 0; frame < 6; ++frame )
    {
        (void)director.step( Util::kStep, target );
    }
    SW_REQUIRE_TRUE( director.isBlending() ); // 0.1 초 — 0.5 초 블렌드의 중간이다
    // 프리셋이 아직 쓰지 않는 상태 칸도 싣는다 — 암 · look-ahead · 흔들림 위상이 빠지면 되살린 카메라가 처음부터 다시 쌓는다.
    CameraModeState& state = director.getModeState();
    state._armLength       = 3.5f;
    state._lookAhead       = float3{ 0.25f, 0.0f, -0.5f };
    state._bobPhase        = 1.25f;
    state._bAimValid       = SW_TRUE;

    Archive written;
    director.writeState( written );
    CameraDirector restored;
    Archive        reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading, catalog ) );
    SW_EXPECT_TRUE( restored.getActivePresetID() == director.getActivePresetID() );
    SW_EXPECT_EQUAL( director.getLayerCount(), restored.getLayerCount() );
    const CameraModeState& restoredState = restored.getModeState();
    SW_EXPECT_NEAR( 3.5f, restoredState._armLength, 1.0e-6f );
    SW_EXPECT_NEAR( -0.5f, restoredState._lookAhead._z, 1.0e-6f );
    SW_EXPECT_NEAR( 1.25f, restoredState._bobPhase, 1.0e-6f );
    SW_EXPECT_TRUE( restoredState._bAimValid == SW_TRUE );

    const CameraPose expected = director.step( Util::kStep, target );
    const CameraPose actual   = restored.step( Util::kStep, target );
    SW_EXPECT_NEAR( expected._position._x, actual._position._x, 1.0e-5f );
    SW_EXPECT_NEAR( expected._position._y, actual._position._y, 1.0e-5f );
    SW_EXPECT_NEAR( expected._position._z, actual._position._z, 1.0e-5f );

    CameraDirector untouched;
    SW_REQUIRE_TRUE( untouched.activatePreset( catalog, hashed_string( "orbit" ) ) );
    Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( untouched.readState( truncated, catalog ) );
    SW_EXPECT_TRUE( untouched.getActivePresetID() == hashed_string( "orbit" ) );
    SW_EXPECT_EQUAL( 1u, untouched.getLayerCount() );
}

/**
 * @brief [CameraDirectorTest] 상태 왕복: 얼린 층(다른 화면에서 넘어온 블렌드 출발점)의 후처리 칸이 모두 살아 다음 프레임 후처리가 같다
 * @details 얼린 층은 저장한 포즈를 그대로 낸다. 포즈의 칸을 손으로 고르면 블룸 문턱 · 화이트 밸런스 · 톤 곡선 같은 칸이 기본값으로 돌아와 화면이 튄다.
 */
SW_TEST_CASE( CameraDirectorTest, StateRoundTripKeepsTheFrozenPostProcess )
{
    namespace Util = CameraDirectorTestUtil;
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::kCatalogXML, "test.cameras.xml" ) );

    const CameraTarget target{};
    CameraDirector     director;
    SW_REQUIRE_TRUE( director.activatePreset( catalog, hashed_string( "orbit" ) ) );
    (void)director.step( Util::kStep, target );
    CameraPose from;
    from._postProcess._bloomThreshold   = 2.0f;
    from._postProcess._whiteTemperature = 4000.0f;
    from._postProcess._toneCurve        = ToneCurve::ACES;
    BlendCurveDef blend;
    blend._curve    = BlendCurve::SmoothStep;
    blend._duration = Duration::fromSeconds( 0.5f );
    director.blendFromPose( from, blend );
    (void)director.step( Util::kStep, target );
    SW_REQUIRE_TRUE( director.isBlending() );

    Archive written;
    director.writeState( written );
    CameraDirector restored;
    Archive        reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading, catalog ) );

    const CameraPose expected = director.step( Util::kStep, target );
    const CameraPose actual   = restored.step( Util::kStep, target );
    SW_EXPECT_NEAR( expected._postProcess._bloomThreshold, actual._postProcess._bloomThreshold, 1.0e-5f );
    SW_EXPECT_NEAR( expected._postProcess._whiteTemperature, actual._postProcess._whiteTemperature, 1.0e-2f );
    SW_EXPECT_TRUE( expected._postProcess._toneCurve == actual._postProcess._toneCurve );
    SW_EXPECT_TRUE( actual._postProcess._bloomThreshold > PostProcessSettings{}._bloomThreshold ); // 출발점 쪽 값이 섞여 있다
}

/** @brief [CameraCollisionProbeTest] `<Collision>` 에 막는 레이어(layers)가 없으면 오류이고 카탈로그를 파일째 거절한다 — 코드가 레이어 이름을 짐작하면 없는 이름에서 암 충돌이 조용히 꺼진다(감사 G-11) */
SW_TEST_CASE( CameraCollisionProbeTest, MissingLayersIsAnError )
{
    SW_EXPECT_LOG( "CameraPreset.CollisionNeedsLayers" );
    SW_EXPECT_LOG( "CameraPreset.PresetInvalidFieldsSkipped" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="bare">
        <View mode="Orbit" pitch="22.918312" yaw="0" distance="8" offset="0,1,0"/>
        <Collision radius="0.25" minDistance="0.4"/>
    </Preset>
    <Preset id="layered">
        <View mode="Orbit" pitch="22.918312" yaw="0" distance="8" offset="0,1,0"/>
        <Collision radius="0.25" minDistance="0.4" layers="Default,Static"/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="layered">
        <View mode="Orbit" pitch="22.918312" yaw="0" distance="8" offset="0,1,0"/>
        <Collision radius="0.25" minDistance="0.4" layers="Default,Static"/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    const CameraPresetDef* pLayered = catalog.find( hashed_string( "layered" ) );
    SW_REQUIRE_NOT_NULL( pLayered );
    SW_EXPECT_EQUAL( size_t( 2 ), pLayered->_collision._listLayer.size() );
}

/** @brief [CameraPresetCatalogTest] 위치 · 회전 · 암 당김 · 복귀의 스프링과 기준 키를 저마다 읽고, 적지 않은 당김은 바로(강성 0)이며 적지 않은 복귀는 기본 스프링이다 */
SW_TEST_CASE( CameraPresetCatalogTest, SpringsAndReferenceHeightAreRead )
{
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="damped">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0" referenceHeight="1.8"/>
        <Damping><position stiffness="120" dampingRatio="0.7"/><orientation stiffness="400"/></Damping>
        <Collision layers="Default"><pull stiffness="900"/><recover stiffness="40" dampingRatio="1.2"/></Collision>
    </Preset>
    <Preset id="plain">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
        <Collision layers="Default"/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    const CameraPresetDef* const pDamped = catalog.find( hashed_string( "damped" ) );
    const CameraPresetDef* const pPlain   = catalog.find( hashed_string( "plain" ) );
    SW_REQUIRE_TRUE( pDamped != nullptr && pPlain != nullptr );
    SW_EXPECT_NEAR( 1.8f, pDamped->_view._referenceHeight, 1.0e-5f );
    SW_EXPECT_NEAR( 120.0f, pDamped->_damping._position._stiffness, 1.0e-3f );
    SW_EXPECT_NEAR( 0.7f, pDamped->_damping._position._dampingRatio, 1.0e-5f );
    SW_EXPECT_NEAR( 400.0f, pDamped->_damping._orientation._stiffness, 1.0e-3f );
    SW_EXPECT_NEAR( 1.0f, pDamped->_damping._orientation._dampingRatio, 1.0e-5f );
    SW_EXPECT_NEAR( 900.0f, pDamped->_collision._pull._stiffness, 1.0e-3f );
    SW_EXPECT_NEAR( 40.0f, pDamped->_collision._recover._stiffness, 1.0e-3f );
    SW_EXPECT_NEAR( 1.2f, pDamped->_collision._recover._dampingRatio, 1.0e-5f );
    SW_EXPECT_EQUAL( 0.0f, pPlain->_damping._position._stiffness );
    SW_EXPECT_EQUAL( 0.0f, pPlain->_collision._pull._stiffness );
    SW_EXPECT_TRUE( pPlain->_collision._recover._stiffness > 0.0f );
}

/** @brief [CameraDirectorTest] 상태 왕복: 움직이는 대상을 따라가던 스프링의 속도도 살아, 되살린 카메라가 여러 프레임 뒤에도 같은 자리에 있다 */
SW_TEST_CASE( CameraDirectorTest, StateRoundTripKeepsTheSpringVelocity )
{
    namespace Util = CameraDirectorTestUtil;
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::kCatalogXML, "test.cameras.xml" ) );
    CameraDirector director;
    SW_REQUIRE_TRUE( director.activatePreset( catalog, hashed_string( "follow" ) ) );
    CameraTarget target{};
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        target._focus._x += 0.1f;
        target._yaw += 0.02f;
        (void)director.step( Util::kStep, target );
    }
    SW_EXPECT_TRUE( director.getModeState()._springVelocity.getLength() > 1.0f );

    Archive written;
    director.writeState( written );
    CameraDirector restored;
    Archive        reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading, catalog ) );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        const float3 expected = director.step( Util::kStep, target )._position;
        const float3 actual   = restored.step( Util::kStep, target )._position;
        SW_EXPECT_NEAR( 0.0f, float3::getDistance( expected, actual ), 1.0e-4f );
    }
}

/** @brief [CameraPresetCatalogTest] 결함: 축 하나라도 boundsMin 이 boundsMax 보다 크거나 zoomMax 가 zoomMin 보다 작은 `<Confiner>` 를 받아 카메라가 상자 밖 모서리에 박혔다. 이제 파일째 거절한다 */
SW_TEST_CASE( CameraPresetCatalogTest, InvertedConfinerRangesAreErrors )
{
    SW_EXPECT_LOG( "CameraPreset.ConfinerBoundsInverted" );
    SW_EXPECT_LOG( "CameraPreset.ConfinerZoomMaxBelowZoomMin" );
    SW_EXPECT_LOG( "CameraPreset.PresetInvalidFieldsSkipped" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="boxed">
        <View mode="OrthoTopDown" pitch="60" yaw="0" distance="30" offset="0,0,0"/>
        <Confiner bounds="true" boundsMin="0,0,64" boundsMax="64,0,0"/>
    </Preset>
    <Preset id="zoomed">
        <View mode="OrthoTopDown" pitch="60" yaw="0" distance="30" offset="0,0,0"/>
        <Confiner zoomMin="90" zoomMax="12"/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_EXPECT_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="boxed">
        <View mode="OrthoTopDown" pitch="60" yaw="0" distance="30" offset="0,0,0"/>
        <Confiner zoomMin="12" zoomMax="90" bounds="true" boundsMin="0,0,0" boundsMax="64,0,64"/>
    </Preset>
</CameraPresetCatalog>)",
                                                  "test.cameras.xml" ) );
}

/** @brief [CameraPresetCatalogTest] `Custom` 블렌드의 `<Key>` 를 읽고, 시간 순이 아니면 거절한다 */
SW_TEST_CASE( CameraPresetCatalogTest, CustomBlendKeysAreReadInTimeOrder )
{
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="eye">
        <View mode="FirstPerson" offset="0,1.7,0"/>
        <BlendIn curve="Custom" duration="0.4"><Key time="0" value="0"/><Key time="0.5" value="0.8"/><Key time="1" value="1"/></BlendIn>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    const CameraPresetDef* pEye = catalog.find( hashed_string( "eye" ) );
    SW_REQUIRE_NOT_NULL( pEye );
    SW_REQUIRE_EQUAL( size_t( 3 ), pEye->_blendIn._listCustomKey.size() );
    SW_EXPECT_NEAR( 0.8f, pEye->_blendIn._listCustomKey[1]._value, 1e-6f );

    SW_EXPECT_LOG( "CameraPreset.KeysNotTimeOrder" );
    SW_EXPECT_LOG( "CameraPreset.PresetInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="eye">
        <View mode="FirstPerson" offset="0,1.7,0"/>
        <BlendIn curve="Custom" duration="0.4"><Key time="1" value="1"/><Key time="0" value="0"/></BlendIn>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
}

namespace CameraDirectorTestUtil
{
    /** @brief 선택 프리셋 둘과 조준 · 실내 상황(실내가 우선순위가 높고 `*` 줄을 가진다)입니다. */
    constexpr const utf8* kContextCatalogXML = R"(<CameraPresetCatalog>
    <DefaultBlend curve="SmoothStep" duration="0.5"/>
    <Context name="Aim" priority="10" action="Aim">
        <Map from="orbit" to="orbit_aim"/>
    </Context>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Preset id="follow"><View mode="Follow" pitch="15.000035" yaw="0" distance="6" offset="0,1.6,0"/></Preset>
    <Preset id="orbit_aim"><View mode="Orbit" pitch="10.000004" yaw="0" distance="4" offset="0,1.5,0"/></Preset>
    <Preset id="indoor"><View mode="Follow" pitch="5.000002" yaw="0" distance="3" offset="0,1.6,0"/></Preset>
    <Context name="Indoor" priority="20">
        <Map from="*" to="indoor"/>
    </Context>
</CameraPresetCatalog>)";
} // namespace CameraDirectorTestUtil

/** @brief [CameraContextTest] 켜진 상황은 선택 프리셋의 줄이 있을 때만 바꾸고, 여럿이면 우선순위가 큰 쪽이 이기며, 상황 프리셋은 순환 대상이 아니다 */
SW_TEST_CASE( CameraContextTest, ResolvesByPriorityAndSelectedPreset )
{
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( CameraDirectorTestUtil::kContextCatalogXML, "test.cameras.xml" ) ); // 상황이 프리셋보다 앞에 적혀도 된다
    const hashed_string orbit( "orbit" );
    const hashed_string follow( "follow" );
    const hashed_string aim( "Aim" );
    const hashed_string indoor( "Indoor" );

    SW_EXPECT_TRUE( orbit == catalog.resolveContextPreset( orbit, {} ) );
    SW_EXPECT_TRUE( hashed_string( "orbit_aim" ) == catalog.resolveContextPreset( orbit, { aim } ) );
    SW_EXPECT_TRUE( follow == catalog.resolveContextPreset( follow, { aim } ) ); // follow 에는 조준 줄이 없다
    SW_EXPECT_TRUE( hashed_string( "indoor" ) == catalog.resolveContextPreset( orbit, { aim, indoor } ) );
    SW_EXPECT_TRUE( hashed_string( "indoor" ) == catalog.resolveContextPreset( follow, { indoor } ) );

    SW_EXPECT_TRUE( catalog.isContextPreset( hashed_string( "orbit_aim" ) ) );
    SW_EXPECT_FALSE( catalog.isContextPreset( orbit ) );
    SW_REQUIRE_NOT_NULL( catalog.findContext( aim ) );
    SW_EXPECT_TRUE( hashed_string( "Aim" ) == catalog.findContext( aim )->_action );
    SW_EXPECT_NULL( catalog.findContext( hashed_string( "Vehicle" ) ) );
}

/** @brief [CameraContextTest] 없는 프리셋을 부르는 줄 · 줄 없는 상황 · 두 번 적은 상황은 오류이고 카탈로그를 파일째 거절한다 — 켜는 순간 조용히 아무 일도 없게 두지 않는다 */
SW_TEST_CASE( CameraContextTest, UnknownPresetAndEmptyContextAreErrors )
{
    SW_EXPECT_LOG( "CameraPreset.ContextUnknownPreset" );
    SW_EXPECT_LOG( "CameraPreset.ContextNeedsMaps" );
    SW_EXPECT_LOG( "CameraPreset.ContextDefinedTwice" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Context name="Aim" priority="10">
        <Map from="orbit" to="missing"/>
        <Map from="orbit" to="orbit"/>
    </Context>
    <Context name="Aim" priority="5"><Map from="orbit" to="orbit"/></Context>
    <Context name="Empty" priority="1"/>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    SW_EXPECT_NULL( catalog.findContext( hashed_string( "Aim" ) ) );
    SW_EXPECT_NULL( catalog.findContext( hashed_string( "Empty" ) ) );
}

/** @brief [CameraContextTest] 나머지가 맞아도 없는 프리셋을 부르는 줄 하나로 파일째 거절한다. 결함: 그 줄만 빼고 로드가 성공했다 */
SW_TEST_CASE( CameraContextTest, OneUnknownPresetLineFailsTheLoad )
{
    SW_EXPECT_LOG( "CameraPreset.ContextUnknownPreset" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Context name="Aim" priority="10"><Map from="orbit" to="missing"/><Map from="orbit" to="orbit"/></Context>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Context name="Aim" priority="10"><Map from="orbit" to="orbit"/></Context>
</CameraPresetCatalog>)",
                                                  "test.cameras.xml" ) );
    SW_REQUIRE_NOT_NULL( catalog.findContext( hashed_string( "Aim" ) ) );
}

/** @brief [CameraPresetCatalogTest] 같은 `from` · `to` 의 `<Blend>` 를 두 번 적으면 파일째 거절한다 — 뒤 줄은 아무도 읽지 않는다 */
SW_TEST_CASE( CameraPresetCatalogTest, RepeatedBlendRowIsRejected )
{
    SW_EXPECT_LOG( "CameraPreset.BlendDefinedTwice" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Blend from="*" to="orbit" curve="Cut"/>
    <Blend from="*" to="orbit" curve="EaseInOut" duration="0.2"/>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
}

/** @brief [CameraContextTest] `<Dolly>` 의 `<Point>` 줄은 적은 순서대로 레일 점이 되고, 모르는 자식 줄은 파일째 거절합니다. */
SW_TEST_CASE( CameraContextTest, DollyPointRowsBecomeTheRail )
{
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="rail"><View mode="Dolly"/><Dolly pathOffset="-2"><Point position="0,2,-10"/><Point position="10,3,-5"/></Dolly></Preset>
</CameraPresetCatalog>)",
                                                  "test.cameras.xml" ) );
    const CameraPresetDef* const pPreset = catalog.find( hashed_string( "rail" ) );
    SW_REQUIRE_NOT_NULL( pPreset );
    SW_REQUIRE_TRUE( pPreset->_dolly._listPoint.size() == 2 );
    SW_EXPECT_NEAR( -10.0f, pPreset->_dolly._listPoint[0]._z, MathUtil::kCoarseEpsilon );
    SW_EXPECT_NEAR( 10.0f, pPreset->_dolly._listPoint[1]._x, MathUtil::kCoarseEpsilon );
    SW_EXPECT_NEAR( -2.0f, pPreset->_dolly._pathOffset, MathUtil::kCoarseEpsilon );

    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "CameraPreset.PresetInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="rail"><View mode="Dolly"/><Dolly><Point position="0,0,0"/><Point position="1,0,0"/><Ponit position="2,0,0"/></Dolly></Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
}

/**
 * @brief [CameraDirectorTest] 결함: 대상의 순간이동을 앞보기가 속도로, 감쇠가 이동으로 읽어 문 · 리스폰 뒤 카메라가 두 자리 사이를 쓸고 갔다 — 운동을 지운 순간이동은 새 자리에서 컷으로 시작하고,
 *        속도를 잇는 순간이동은 감쇠로 따라가되 앞보기에 넣지 않는다
 */
SW_TEST_CASE( CameraDirectorTest, TeleportedTargetIsNotMotion )
{
    namespace Util = CameraDirectorTestUtil;
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::kCatalogXML, "test.cameras.xml" ) );
    const CameraPresetDef* pFollow = catalog.find( hashed_string( "follow" ) );
    SW_REQUIRE_NOT_NULL( pFollow );
    CameraPresetDef def              = *pFollow;
    def._framing._lookAheadTime      = Duration::fromSeconds( 0.5 );
    def._framing._lookAheadSmoothing = Duration::zero();
    BlendCurveDef cut;
    cut._curve = BlendCurve::Cut;
    const CameraTarget start{};
    CameraTarget       far{};
    far._focus = float3{ 100.0f, 0.0f, 0.0f };

    CameraDirector fresh;
    fresh.activatePreset( def, cut );
    const CameraPose atFar = fresh.step( Util::kStep, far );

    CameraDirector director;
    director.activatePreset( def, cut );
    (void)director.step( Util::kStep, start );
    (void)director.consumeCut();
    director.onTargetTeleported( TeleportType::ResetPhysics );
    const CameraPose respawned = director.step( Util::kStep, far );
    SW_EXPECT_NEAR( atFar._position._x, respawned._position._x, 1.0e-3f );
    SW_EXPECT_NEAR( atFar._position._z, respawned._position._z, 1.0e-3f );
    SW_EXPECT_TRUE( director.consumeCut() );

    CameraDirector carried;
    carried.activatePreset( def, cut );
    (void)carried.step( Util::kStep, start );
    (void)carried.consumeCut();
    carried.onTargetTeleported( TeleportType::TeleportPhysics );
    (void)carried.step( Util::kStep, far );
    SW_EXPECT_TRUE( carried.getPose()._position._x < 99.0f ); // 감쇠로 따라간다
    SW_EXPECT_NEAR( 0.0f, carried.getModeState()._lookAhead.getLength(), 1.0e-4f );
    SW_EXPECT_FALSE( carried.consumeCut() );
}

/** @brief [CameraDirectorTest] 대상이 링크를 넘으면 감쇠 포즈 · 시선 · 초점을 함께 옮긴다 — 다음 프레임이 옛 자리에서 끌려오지 않고 출구 방향을 본다 */
SW_TEST_CASE( CameraDirectorTest, LinkTraversalMovesTheCameraWithTheTarget )
{
    namespace Util = CameraDirectorTestUtil;
    CameraPresetCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::kCatalogXML, "test.cameras.xml" ) );
    BlendCurveDef cut;
    cut._curve = BlendCurve::Cut;
    CameraDirector director;
    SW_REQUIRE_TRUE( director.activatePreset( catalog, hashed_string( "follow" ) ) );
    const CameraTarget start{};
    for ( int32 frame = 0; frame < 120; ++frame )
    {
        (void)director.step( Util::kStep, start );
    }
    const float3 before = director.getPose()._position;

    const SceneLinkTransform link = SceneLinkTransform::make( float3{}, quaternion::makeFromYawPitchRoll( MathUtil::kPi, 0.0f, 0.0f ), float3{ 20.0f, 0.0f, 0.0f },
                                                              quaternion::makeFromYawPitchRoll( MathUtil::kHalfPi, 0.0f, 0.0f ), true );
    director.onTargetTraversedLink( link );
    CameraTarget arrived;
    arrived._focus            = link.transformPoint( start._focus );
    arrived._yaw              = link.transformYaw( start._yaw );
    const CameraPose after    = director.step( Util::kStep, arrived );
    const float3     expected = link.transformPoint( before );
    SW_EXPECT_NEAR( expected._x, after._position._x, 0.01f );
    SW_EXPECT_NEAR( expected._y, after._position._y, 0.01f );
    SW_EXPECT_NEAR( expected._z, after._position._z, 0.01f );
}

SW_TEST_FILE_END()
