/**
 * @file TestBindlessIndexValidationLayer.cpp
 * @brief 바인드 시점의 bindless 인덱스 생존 · 구조 버퍼 원소 크기 검사 겹(`BindlessIndexValidationLayer`, 개발 기능이 붙인다) 테스트입니다.
 * @details 생존 판정은 가짜 디바이스(살아 있는 번호 목록)로 대신한다. 보고 기록은 겹이 들어 케이스마다 새로 선다.
 *          검사 수준은 진단 정책이 정하므로 케이스마다 개발 변수(`gv_validateBindlessIndex`)를 올려 내보내고, 끝나면 되돌린다.
 *          그 변수가 DevTools(`RenderDiagnosticsVariables.cpp`)에 있어 테스트도 DevTools 짝 폴더에 둔다(EngineDev 는 DevTools 를 링크하지 않는다).
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Delegate/DecoratorChain.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    SW_EXTERN_TEST_GLOBAL_VARIABLE( BindlessIndexCheck, gv_validateBindlessIndex ); // `RenderDiagnosticsVariables.cpp` 가 정의한다
} // namespace sw

SW_TEST_FILE_BEGIN( TestBindlessIndexValidationLayer )

using namespace sw;

namespace
{
    /** @struct BindlessIndexValidationLayerTestAccess @brief `BindlessIndexValidationLayer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BindlessIndexValidationLayerTestAccess
    {
        static constexpr const utf8* kGetReportCount = "getReportCount";
        static constexpr const utf8* kGetAbsentNoteCount = "getAbsentNoteCount";
        static constexpr const utf8* kGetStrideReportCount = "getStrideReportCount";

        static uint32 getReportCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetReportCount ); }
        static uint32 getAbsentNoteCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetAbsentNoteCount ); }
        static uint32 getStrideReportCount( const BindlessIndexValidationLayer& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetStrideReportCount ); }
    };

    /** @brief 케이스마다 새 검사 겹과 검사 수준입니다 — 순서가 섞여도 다른 케이스의 기록 · 수준을 보지 않습니다. */
    struct BindlessIndexValidationLayerTest
    {
        BindlessIndexCheck           _previousLevel;
        BindlessIndexValidatorBase   _base;
        BindlessIndexValidationLayer _layer{ _base };

        BindlessIndexValidationLayerTest()
            : _previousLevel{ gv_validateBindlessIndex }
        {
            setLevel( BindlessIndexCheck::DeadIndex );
        }
        ~BindlessIndexValidationLayerTest() { setLevel( _previousLevel ); }
        BindlessIndexValidationLayerTest( const BindlessIndexValidationLayerTest& )            = delete;
        BindlessIndexValidationLayerTest& operator=( const BindlessIndexValidationLayerTest& ) = delete;

        static void setLevel( BindlessIndexCheck level )
        {
            gv_validateBindlessIndex = level;
            RenderDiagnostics::publish();
        }
    };
} // namespace

/**
 * @brief [BindlessIndexValidationLayerTest] 무효 번호 · 살아 있는 번호는 통과, 죽은 번호만 걸린다 — 디바이스가 든 칸을 지나 겹에 닿는다
 * @details `kInvalidDescriptorIndex` 는 "안 걸렸다" 는 정상 값이라(셰이더가 폴백한다) 묻지도 않는다. 해제한 번호와 다른 공간의 번호가 걸린다.
 *          RHI 가 하는 것처럼 칸을 디바이스에 걸고, 바인드 자리(`BindlessIndexCheckSite`)는 그 칸만 본다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, OnlyDeadIndicesFail )
{
    SW_EXPECT_LOG( "RHI.BindlessIndexDead" );
    test::FakeRHIDevice device;
    device._listLiveTextureIndex.push_back( RHIDescriptorIndex{ 3 } );
    device._listLiveBufferIndex.push_back( RHIDescriptorIndex{ 7 } );

    DecoratorChain<IBindlessIndexValidator> slot{ _base };
    BindlessIndexValidationLayer*           pLayer       = nullptr;
    const Subscription                      subscription = slot.add( SW_DELEGATE_LAMBDA( DecoratorChain<IBindlessIndexValidator>::FactoryDelegate, [&pLayer]( IBindlessIndexValidator& inner )
    {
        unique_ptr<BindlessIndexValidationLayer> pMade = make_unique<BindlessIndexValidationLayer>( inner );
        pLayer                                         = pMade.get();
        return unique_ptr<IBindlessIndexValidator>{ std::move( pMade ) };
    } ) );
    (void)slot.applyAtFrameBoundary();
    SW_REQUIRE_TRUE( pLayer != nullptr );
    device.setBindlessIndexValidatorSlot( &slot );

    const BindlessIndexCheckSite site{ &device, hashed_string( "ForwardTransparent" ) };
    const hashed_string          shadowField{ "g_ShadowMapIndex" };
    const hashed_string          lightField{ "g_SwLightsIndex" };
    SW_EXPECT_TRUE( site.isEnabled() );
    SW_EXPECT_TRUE( site.validate( RHITextureSRVIndex{}, shadowField ) );
    SW_EXPECT_TRUE( site.validate( RHITextureSRVIndex{ 3 }, shadowField ) );
    SW_EXPECT_TRUE( site.validate( RHIBufferSRVIndex{ 7 }, lightField ) );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( *pLayer ) );

    // 해제된(목록에 없는) 번호, 그리고 버퍼 번호를 텍스처 자리에 넣은 것.
    SW_EXPECT_FALSE( site.validate( RHITextureSRVIndex{ 4 }, shadowField ) );
    SW_EXPECT_FALSE( site.validate( RHITextureSRVIndex{ 7 }, lightField ) );
    SW_EXPECT_EQUAL( 2u, BindlessIndexValidationLayerTestAccess::getReportCount( *pLayer ) );
    device.setBindlessIndexValidatorSlot( nullptr );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 수준이 Off 면 겹이 붙어 있어도 묻지 않는다
 * @details Release 의 기본이다(검사는 드로우마다 읽기 잠금 하나). 겹을 붙인 채 수준만 내려도 바인드 경로가 생존 질의를 건너뛴다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, OffLevelSkipsTheCheck )
{
    setLevel( BindlessIndexCheck::Off );
    test::FakeRHIDevice device;
    SW_EXPECT_FALSE( _layer.isEnabled() );
    SW_EXPECT_TRUE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 9 }, hashed_string( "ForwardOpaque" ), hashed_string( "MaterialTexture" ), 0 ) );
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

    SW_EXPECT_FALSE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 9 }, passName, field, 0 ) );
    SW_EXPECT_FALSE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 9 }, passName, field, 0 ) );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
    SW_EXPECT_FALSE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 10 }, passName, field, 0 ) );
    SW_EXPECT_TRUE_MSG( BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) == 1u, "a different value at the same site must not log again" );
    SW_EXPECT_FALSE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 9 }, passName, field, 1 ) );
    SW_EXPECT_FALSE( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 9 }, otherPass, field, 0 ) );
    SW_EXPECT_EQUAL( 3u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] "없음" 번호의 자리 기록은 죽은 번호 보고와 따로 세고, 자리마다 한 번이다
 * @details `BindlessIndexCheck::TraceAbsent` 가 남기는 정보 로그다. 오류(죽은 번호) 수에 섞이면 "검사가 결함을 찾았다" 를 셀 수 없다. 그 아래 수준은 적지 않는다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, AbsentNotesAreCountedApart )
{
    const hashed_string material{ "GlassMaterial" };
    const hashed_string field{ "_albedoMap" };
    _layer.recordAbsent( material, field, 0 );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getAbsentNoteCount( _layer ) );

    setLevel( BindlessIndexCheck::TraceAbsent );
    _layer.recordAbsent( material, field, 0 );
    _layer.recordAbsent( material, field, 0 );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getAbsentNoteCount( _layer ) );
    SW_EXPECT_EQUAL( 0u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

/**
 * @brief [BindlessIndexValidationLayerTest] 구조 버퍼 원소 크기가 셰이더 선언과 다를 때만 걸리고, 자리마다 한 번 보고한다
 * @details 0 은 "모름"(리플렉션이 크기를 못 줬거나 구조 버퍼가 아닌 번호)이라 묻지 않는다. 죽은 번호 보고 수에 섞이지 않는다.
 *          크기는 디바이스의 표에서 읽는다 — 겹이 붙기 전에 만든 버퍼도 본다.
 */
SW_TEST_CASE_F( BindlessIndexValidationLayerTest, StrideMismatchReportsEachSiteOnce )
{
    SW_EXPECT_LOG( "RHI.StructuredStrideMismatch" );
    test::FakeRHIDevice device;
    const hashed_string passName{ "ForwardOpaque" };
    const hashed_string field{ "SwLights" };

    device.getBufferStrideTable().record( RHIBufferSRVIndex{ 5 }, 80 );
    device.getBufferStrideTable().record( RHIBufferSRVIndex{ 6 }, 64 );
    SW_EXPECT_TRUE( _layer.validateStride( device, passName, field, 80, RHIBufferSRVIndex{ 5 } ) );
    SW_EXPECT_TRUE( _layer.validateStride( device, passName, field, 0, RHIBufferSRVIndex{ 6 } ) );
    SW_EXPECT_TRUE( _layer.validateStride( device, passName, field, 80, RHIBufferSRVIndex{ 9 } ) ); // 적지 않은 번호
    SW_EXPECT_FALSE( _layer.validateStride( device, passName, field, 80, RHIBufferSRVIndex{ 6 } ) );
    SW_EXPECT_FALSE( _layer.validateStride( device, passName, field, 80, RHIBufferSRVIndex{ 6 } ) );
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
    atomic<uint32>      failCount{ 0 };
    vector<thread> listThread;
    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [this, &device, &failCount, &passName, &field]()
        {
            for ( uint32 repeat = 0; repeat < 64; ++repeat )
            {
                if ( _layer.validateIndex( device, RHIViewableType::Texture, RHIDescriptorIndex{ 42 }, passName, field, 0 ) == false )
                    failCount.fetch_add( 1 );
            }
        } );
    }
    for ( thread& worker : listThread )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( kThreadCount * 64u, failCount.load() );
    SW_EXPECT_EQUAL( 1u, BindlessIndexValidationLayerTestAccess::getReportCount( _layer ) );
}

SW_TEST_FILE_END()
