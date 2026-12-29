#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/RealtimeReflectionCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Rendering/Graphics/Lighting/ReflectionProbeAssetTestAccess.h"

SW_TEST_FILE_BEGIN( TestRealtimeReflectionCapture )

// 실시간 반사 프로브의 게임 스레드 쪽 — 렌더러 대신 우편함에 면을 올려 한 바퀴(여섯 면 → 접기 → 갈아 끼우기)를 돈다. 접기는 워커가 하므로 갈아 끼운 수가 오를 때까지 갱신을 돌린다.

using namespace sw;

namespace
{
    constexpr uint32 kMipCount  = 3;
    constexpr uint32 kFaceCount = ReflectionProbeAsset::kFaceCount;

    /** @brief 실시간 프로브들과 렌더러 흉내입니다. */
    struct RealtimeReflectionFixture
    {
        GameObjectManager         _manager;
        FrameViewCaptureMailbox   _mailbox;
        RealtimeReflectionCapture _capture;
        RenderViewRequest         _request;

        ReflectionProbeComponent* addProbe( const float3& position, bool bRealtime )
        {
            GameObject* const         pObject = _manager.createGameObject( hashed_string( "Probe" ) );
            ReflectionProbeComponent* pProbe  = pObject != nullptr ? pObject->addComponent<ReflectionProbeComponent>() : nullptr;
            if ( pProbe == nullptr )
                return nullptr;
            pProbe->setLocalPosition( position );
            pProbe->setRealtime( bRealtime );
            _manager.flushSceneTransforms();
            return pProbe;
        }

        bool update() { return _capture.update( _manager, _mailbox, kMipCount, _request ); }

        /** @brief 부탁받은 면을 밝기 @p brightness 로 그려 올립니다(렌더러가 하는 일). 면은 작게 올린다 — 받은 크기로 접는다. */
        void renderRequest( float32 brightness )
        {
            constexpr uint32       kSize      = 8;
            const half             value      = half::fromFloat( brightness );
            const half             arrHalf[4] = { value, value, value, half::fromFloat( 1.0f ) };
            FrameViewCaptureResult result;
            result._serial   = _request._captureSerial;
            result._width    = kSize;
            result._height   = kSize;
            result._rowBytes = kSize * static_cast<uint32>( sizeof( arrHalf ) );
            result._bytes.resize( static_cast<size_t>( result._rowBytes ) * kSize );
            for ( size_t offset = 0; offset < result._bytes.size(); offset += sizeof( arrHalf ) )
            {
                Memory::copy( result._bytes.data() + offset, arrHalf, sizeof( arrHalf ) );
            }
            _mailbox.setDrawnSerial( result._serial );
            _mailbox.publish( std::move( result ) );
        }

        /** @brief 여섯 면을 그려 올리고 접은 데이터를 갈아 끼우는 갱신까지 돕니다. 첫 `update` 로 요청이 이미 있어야 한다. */
        void runCycle( float32 brightness )
        {
            const uint32 updateCount = _capture.getUpdateCount();
            for ( uint32 faceIndex = 0; faceIndex < kFaceCount; ++faceIndex )
            {
                renderRequest( brightness );
                SW_EXPECT_TRUE( update() );
            }
            SW_EXPECT_TRUE( test::TestRunner::waitUntil( [this, updateCount]() { return update() && _capture.getUpdateCount() != updateCount; } ) );
        }
    };
} // namespace

/** @brief [RealtimeReflectionCaptureTest] 켠 프로브가 없으면 뷰를 싣지 않는다 — 구운 프로브만 있는 씬에는 비용이 없다 */
SW_TEST_CASE( RealtimeReflectionCaptureTest, NoRealtimeProbeAddsNoView )
{
    RealtimeReflectionFixture fixture;
    SW_EXPECT_FALSE( fixture.update() );
    ReflectionProbeComponent* const pProbe = fixture.addProbe( float3{}, false );
    SW_REQUIRE_NOT_NULL( pProbe );
    SW_EXPECT_FALSE( fixture.update() );
    pProbe->setRealtime( true );
    SW_EXPECT_TRUE( fixture.update() );
    pProbe->setRealtime( false );
    SW_EXPECT_FALSE( fixture.update() );
}

/** @brief [RealtimeReflectionCaptureTest] 면 하나를 부탁하고 그림이 올 때까지 다시 그리게 하지 않는다. 여섯이 모이면 프로브 데이터가 그 밝기로 바뀐다 */
SW_TEST_CASE( RealtimeReflectionCaptureTest, SixFacesReplaceTheProbeData )
{
    RealtimeReflectionFixture       fixture;
    const float3                    position{ 1.0f, 2.0f, 3.0f };
    ReflectionProbeComponent* const pProbe = fixture.addProbe( position, true );
    SW_REQUIRE_NOT_NULL( pProbe );
    SW_REQUIRE_TRUE( fixture.update() );
    SW_EXPECT_TRUE( fixture._request._bRender == SW_TRUE );
    SW_EXPECT_NOT_EQUAL( fixture._request._captureSerial, uint64{ 0 } );
    SW_EXPECT_EQUAL( fixture._request._viewID, RealtimeReflectionCapture::kViewID );
    SW_EXPECT_NULL( pProbe->findProbeData() );

    // 그렸지만 되읽는 중 — 같은 그림을 기다릴 뿐 다시 그리게 하지 않는다. 되읽기가 실패하면(0 으로 돌아간다) 다시 부탁한다.
    const uint64 serial = fixture._request._captureSerial;
    fixture._mailbox.setDrawnSerial( serial );
    SW_EXPECT_TRUE( fixture.update() );
    SW_EXPECT_TRUE( fixture._request._bRender == SW_FALSE );
    fixture._mailbox.setDrawnSerial( 0 );
    SW_EXPECT_TRUE( fixture.update() );
    SW_EXPECT_TRUE( fixture._request._bRender == SW_TRUE );
    SW_EXPECT_EQUAL( fixture._request._captureSerial, serial );

    fixture.runCycle( 2.0f );
    SW_EXPECT_EQUAL( fixture._capture.getUpdateCount(), 1u );
    const ReflectionProbeAsset* pData = pProbe->findProbeData();
    SW_REQUIRE_NOT_NULL( pData );
    SW_EXPECT_NEAR( ReflectionProbeAssetTestAccess::sampleLevel( *pData, 0u, float3{ 0.0f, 1.0f, 0.0f } )._x, 2.0f, 0.01f );
    SW_EXPECT_NEAR( ( pData->_capturePosition - position ).getLength(), 0.0f, 1.0e-3f );

    const uint32 revision = pProbe->getProbeDataRevision();
    fixture.runCycle( 5.0f );
    SW_EXPECT_EQUAL( fixture._capture.getUpdateCount(), 2u );
    SW_EXPECT_NOT_EQUAL( pProbe->getProbeDataRevision(), revision ); // 프로브 버퍼가 다시 올린다
    pData = pProbe->findProbeData();
    SW_REQUIRE_NOT_NULL( pData );
    SW_EXPECT_NEAR( ReflectionProbeAssetTestAccess::sampleLevel( *pData, 0u, float3{ 0.0f, 1.0f, 0.0f } )._x, 5.0f, 0.01f );
}

/** @brief [RealtimeReflectionCaptureTest] 프로브가 여럿이면 한 바퀴씩 돌아가며 찍는다. 찍던 프로브가 꺼지면 늦게 온 그 그림을 다음 프로브의 면으로 받지 않는다 */
SW_TEST_CASE( RealtimeReflectionCaptureTest, ProbesTakeTurnsAndStaleFacesAreDropped )
{
    RealtimeReflectionFixture       fixture;
    ReflectionProbeComponent* const pFirst  = fixture.addProbe( float3{ -5.0f, 0.0f, 0.0f }, true );
    ReflectionProbeComponent* const pSecond = fixture.addProbe( float3{ 5.0f, 0.0f, 0.0f }, true );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_TRUE( fixture.update() );
    fixture.runCycle( 1.0f );
    SW_EXPECT_NOT_NULL( pFirst->findProbeData() );
    SW_EXPECT_NULL( pSecond->findProbeData() );
    SW_EXPECT_NEAR( fixture._request._position._x, 5.0f, 1.0e-3f ); // 이제 둘째를 찍는다

    fixture.renderRequest( 9.0f );
    const uint64 staleSerial = fixture._request._captureSerial;
    pSecond->setRealtime( false );
    SW_EXPECT_TRUE( fixture.update() );
    SW_EXPECT_NEAR( fixture._request._position._x, -5.0f, 1.0e-3f );
    SW_EXPECT_NOT_EQUAL( fixture._request._captureSerial, staleSerial );
    fixture.runCycle( 3.0f );
    const ReflectionProbeAsset* const pData = pFirst->findProbeData();
    SW_REQUIRE_NOT_NULL( pData );
    SW_EXPECT_NEAR( ReflectionProbeAssetTestAccess::sampleLevel( *pData, 0u, float3{ 1.0f, 0.0f, 0.0f } )._x, 3.0f, 0.01f );
}

/** @brief [RealtimeReflectionCaptureTest] 실시간 데이터는 프로브가 움직여도 다음 바퀴까지 쓴다(찍은 자리로 시차 보정한다). 끄면 비워지고 구운 데이터로 돌아간다 */
SW_TEST_CASE( RealtimeReflectionCaptureTest, MovedProbeKeepsDataUntilRealtimeIsOff )
{
    RealtimeReflectionFixture       fixture;
    ReflectionProbeComponent* const pProbe = fixture.addProbe( float3{}, true );
    SW_REQUIRE_NOT_NULL( pProbe );
    SW_REQUIRE_TRUE( fixture.update() );
    fixture.runCycle( 1.0f );
    pProbe->setLocalPosition( float3{ 4.0f, 0.0f, 0.0f } );
    fixture._manager.flushSceneTransforms();
    const ReflectionProbeAsset* const pData = pProbe->findProbeData();
    SW_REQUIRE_NOT_NULL( pData );
    SW_EXPECT_NEAR( pProbe->computeLocalCapturePosition( *pData )._x, 0.0f, 1.0e-3f );
    pProbe->setRealtime( false );
    SW_EXPECT_NULL( pProbe->findProbeData() );
}

/** @brief [FrameViewCaptureMailboxTest] 기다리는 번호의 그림만 한 번 건넨다 — 버린 번호의 그림은 사라진다 */
SW_TEST_CASE( FrameViewCaptureMailboxTest, OnlyTheWantedSerialIsTaken )
{
    FrameViewCaptureMailbox mailbox;
    FrameViewCaptureResult  result;
    SW_EXPECT_FALSE( mailbox.take( 1u, result ) );
    FrameViewCaptureResult published;
    published._serial = 1u;
    published._width  = 4u;
    mailbox.publish( std::move( published ) );
    SW_EXPECT_TRUE( mailbox.take( 1u, result ) );
    SW_EXPECT_EQUAL( result._width, 4u );
    SW_EXPECT_FALSE( mailbox.take( 1u, result ) );

    published         = FrameViewCaptureResult{};
    published._serial = 2u;
    mailbox.publish( std::move( published ) );
    SW_EXPECT_FALSE( mailbox.take( 3u, result ) );
    SW_EXPECT_FALSE( mailbox.take( 2u, result ) );
}

SW_TEST_FILE_END()
