/**
 * @file TestBindlessIndexValidationLayer.cpp
 * @brief 바인드 시점의 bindless 인덱스 생존 · 구조 버퍼 원소 크기 검사(`BindlessIndexValidationLayer`) 테스트입니다.
 * @details 생존 판정은 가짜 디바이스(살아 있는 번호 목록)로 대신한다. 케이스마다 창구에 걸지 않은 자기 객체를 만들어 보고 기록이 새로 선다.
 *          수준은 개발 변수(`gv_validateBindlessIndex`)라 케이스마다 올리고 끝나면 되돌린다.
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    SW_EXTERN_TEST_GLOBAL_VARIABLE( BindlessIndexCheck, gv_validateBindlessIndex ); // `BindlessIndexValidationLayer.cpp` 가 정의한다
} // namespace sw

SW_TEST_FILE_BEGIN( TestBindlessIndexValidationLayer )

using namespace sw;

namespace
{
    /** @struct BindlessIndexValidationLayerTestAccess @brief `BindlessIndexValidationLayer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BindlessIndexValidationLayerTestAccess
    {
        static constexpr const utf8* kGetReportCount       = "getReportCount";
        static constexpr const utf8* kGetAbsentNoteCount   = "getAbsentNoteCount";
        static constexpr const utf8* kGetStrideReportCount = "getStrideReportCount";

        static uint32 getReportCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetReportCount ); }
        static uint32 getAbsentNoteCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetAbsentNoteCount ); }
        static uint32 getStrideReportCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetStrideReportCount ); }
    };

    /** @brief 케이스마다 켜진 새 검사 객체와 검사 수준입니다 — 순서가 섞여도 다른 케이스의 기록 · 수준을 보지 않습니다. */
    struct BindlessIndexValidationLayerTest
    {
        BindlessIndexCheck           _previousLevel;
        BindlessIndexValidationLayer _layer;

        BindlessIndexValidationLayerTest()
            : _previousLevel{ gv_validateBindlessIndex }
        {
            gv_validateBindlessIndex = BindlessIndexCheck::DeadIndex;
            _layer.setActive( true );
        }
        ~BindlessIndexValidationLayerTest() { gv_validateBindlessIndex = _previousLevel; }
        BindlessIndexValidationLayerTest( const BindlessIndexValidationLayerTest& )            = delete;
        BindlessIndexValidationLayerTest& operator=( const BindlessIndexValidationLayerTest& ) = delete;
    };
} // namespace

/**
 * @brief [BindlessIndexValidationLayerTest] 무효 번호 · 살아 있는 번호는 통과, 죽은 번호만 걸린다
 * @details `kInvalidDescriptorIndex` 는 "안 걸렸다" 는 정상 값이라(셰이더가 폴백한다) 오류가 아니다. 해제한 번호와 다른 공간의 번호가 걸린다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, OnlyDeadIndicesFail )
{
    SW_EXPECT_LOG( "RHI.BindlessIndexDead" );
    test::FakeRHIDevice device;
    device._listLiveTextureIndex.push_back( RHIDescriptorIndex{ 3 } );
    device._listLiveBufferIndex.push_back( RHIDescriptorIndex{ 7 } );

    const hashed_string passName{ "ForwardTransparent" };
    const hashed_string shadowField{ "g_ShadowMapIndex" };
    const hashed_string lightField{ "g_SwLightsIndex" };
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{}, passName, shadowField, 0 );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 3 }, passName, shadowField, 0 );
    _layer.onShaderBufferIndex( device, RHIBufferSRVIndex{ 7 }, passName, lightField, 0 );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );

    // 해제된(목록에 없는) 번호, 그리고 버퍼 번호를 텍스처 자리에 넣은 것.
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 4 }, passName, shadowField, 0 );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 7 }, passName, lightField, 0 );
    SW_EXPECT_EQUAL( 2u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 수준이 Off 이거나 꺼져 있으면 보고하지 않는다
 * @details Off 는 Release 의 기본이다(검사는 드로우마다 읽기 잠금 하나). 꺼진 상태는 검증 개발 기능이 붙지 않은 실행이다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, OffLevelOrInactiveSkipsTheCheck )
{
    test::FakeRHIDevice device;
    const hashed_string passName{ "ForwardOpaque" };
    const hashed_string field{ "MaterialTexture" };

    gv_validateBindlessIndex = BindlessIndexCheck::Off;
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, passName, field, 0 );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );

    gv_validateBindlessIndex = BindlessIndexCheck::DeadIndex;
    _layer.setActive( false );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, passName, field, 0 );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 같은 자리(패스 · 필드 · 원소)는 한 번만 보고한다
 * @details 드로우마다 같은 죽은 번호가 걸리므로 자리마다 한 줄이어야 로그가 읽힌다. 원소(머티리얼 텍스처 서수)가 다르면 다른 자리다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, ReportsEachSiteOnce )
{
    SW_EXPECT_LOG( "RHI.BindlessIndexDead" );
    test::FakeRHIDevice device;
    const hashed_string passName{ "ForwardTransparent" };
    const hashed_string otherPass{ "ForwardOpaque" };
    const hashed_string field{ "MaterialTexture" };

    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, passName, field, 0 );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, passName, field, 0 );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 10 }, passName, field, 0 );
    SW_EXPECT_TRUE_MSG( BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) == 1u, "a different value at the same site must not log again" );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, passName, field, 1 );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 9 }, otherPass, field, 0 );
    SW_EXPECT_EQUAL( 3u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] "없음" 번호의 자리 기록은 죽은 번호 보고와 따로 세고, 자리마다 한 번이다
 * @details `BindlessIndexCheck::TraceAbsent` 가 남기는 정보 로그다. 오류(죽은 번호) 수에 섞이면 "검사가 결함을 찾았다" 를 셀 수 없다. 그 아래 수준은 적지 않는다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, AbsentNotesAreCountedApart )
{
    test::FakeRHIDevice device;
    const hashed_string material{ "GlassMaterial" };
    const hashed_string field{ "_albedoMap" };
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{}, material, field, 0 );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getAbsentNoteCount( _layer ) );

    gv_validateBindlessIndex = BindlessIndexCheck::TraceAbsent;
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{}, material, field, 0 );
    _layer.onShaderTextureIndex( device, RHITextureSRVIndex{}, material, field, 0 );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getAbsentNoteCount( _layer ) );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 구조 버퍼 원소 크기가 셰이더 선언과 다를 때만 걸리고, 자리마다 한 번 보고한다
 * @details 0 은 "모름"(리플렉션이 크기를 못 줬거나 적지 않은 번호)이라 묻지 않는다. 죽은 번호 보고 수에 섞이지 않는다.
 *          크기는 꺼진 동안에도 적는다 — 켜기 전에 만든 버퍼도 본다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, StrideMismatchReportsEachSiteOnce )
{
    SW_EXPECT_LOG( "RHI.StructuredStrideMismatch" );
    test::FakeRHIDevice device;
    const hashed_string passName{ "ForwardOpaque" };
    const hashed_string field{ "SwLights" };

    _layer.setActive( false );
    _layer.onStructuredViewCreated( device, RHIBufferSRVIndex{ 5 }, 80 );
    _layer.onStructuredViewCreated( device, RHIBufferSRVIndex{ 6 }, 64 );
    _layer.setActive( true );

    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 5 }, 80, passName, field );
    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 6 }, 0, passName, field );
    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 9 }, 80, passName, field ); // 적지 않은 번호
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getStrideReportCount( _layer ) );

    // 놓은 번호는 잊는다 — 다른 버퍼에 다시 쓰이기 전의 옛 크기로 보고하지 않는다.
    _layer.onStructuredViewReleased( device, RHIBufferSRVIndex{ 6 } );
    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 6 }, 80, passName, field );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getStrideReportCount( _layer ) );

    _layer.onStructuredViewCreated( device, RHIBufferSRVIndex{ 6 }, 64 );
    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 6 }, 80, passName, field );
    _layer.onShaderElementSize( device, RHIBufferSRVIndex{ 6 }, 80, passName, field );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getStrideReportCount( _layer ) );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 병렬 기록 스레드가 같은 자리를 동시에 보고해도 로그는 한 줄이다
 * @details 패스는 여러 워커에서 동시에 기록된다. 보고 기록이 경합하면 같은 줄이 여러 번 나오거나 기록이 깨진다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, ConcurrentReportsLogOnce )
{
    SW_EXPECT_LOG( "RHI.BindlessIndexDead" );
    constexpr uint32    kThreadCount = 8;
    test::FakeRHIDevice device;
    const hashed_string passName{ "ShadowAtlas" };
    const hashed_string field{ "g_ShadowMapIndex" };
    vector<thread>      listThread;
    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [this, &device, &passName, &field]()
        {
            for ( uint32 repeat = 0; repeat < 64; ++repeat )
            {
                _layer.onShaderTextureIndex( device, RHITextureSRVIndex{ 42 }, passName, field, 0 );
            }
        } );
    }
    for ( thread& worker : listThread )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 모듈이 올라올 때 창구에 걸려 있고, 구조 버퍼를 만들면 원소 크기가 창구로 들어온다
 * @details 첫 구조 버퍼(렌더러 초기화)보다 늦게 걸리면 그 버퍼의 어긋남을 놓친다. 만들고 놓는 쪽은 `RHIStructuredBuffer` 하나다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, BoundToTheWindowAtStartup )
{
    SW_EXPECT_LOG( "RHI.StructuredStrideMismatch" );
    SW_EXPECT_TRUE( IShaderResourceSink::getTarget().get() == &BindlessIndexValidationLayer::get() );

    const IShaderResourceSink::Target::Suspension suspension{ IShaderResourceSink::getTarget() };
    const Subscription                            subscription = IShaderResourceSink::getTarget().bind( &_layer );
    test::FakeRHIDevice                           device;
    device._bufferSRV = RHIBufferSRVIndex{ 11 };
    RHIStructuredBuffer buffer;
    SW_REQUIRE_TRUE( buffer.ensureCapacity( &device, 48, 4, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, nullptr ) );
    _layer.onShaderElementSize( device, buffer._srv, 64, hashed_string( "ForwardOpaque" ), hashed_string( "SwInstances" ) );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getStrideReportCount( _layer ) );

    const RHIBufferSRVIndex released = buffer._srv;
    buffer.release( &device );
    _layer.onShaderElementSize( device, released, 64, hashed_string( "ForwardOpaque" ), hashed_string( "SwBatches" ) );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getStrideReportCount( _layer ) );
}

SW_TEST_FILE_END()
