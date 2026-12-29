#include "pch.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUBreadcrumbs )

using namespace sw;

namespace
{
    /** @struct GPUBreadcrumbsTestAccess @brief `GPUBreadcrumbs` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUBreadcrumbsTestAccess
    {
        static constexpr const utf8* kParse = "parse";

        static GPUBreadcrumbs::Report parse( const uint32* pMarker, uint32 markerCount ) { return test::ReflectedMethod<GPUBreadcrumbs::Report( const uint32*, uint32 )>::callStatic<GPUBreadcrumbs>( kParse, pMarker, markerCount ); }
    };
} // namespace

/**
 * @brief [GPUBreadcrumbsTest] DX12 꼴 [시작 칸, 끝 칸] — 끝 칸이 마지막으로 끝난 패스, 그와 다른 시작 칸이 돌던 패스다
 */
SW_TEST_CASE( GPUBreadcrumbsTest, ParseSeparatesCompletedAndInFlight )
{
    const uint32                 arrMarker[] = { 7u, 6u | GPUBreadcrumbs::kEndMarkerBit };
    const GPUBreadcrumbs::Report report      = GPUBreadcrumbsTestAccess::parse( arrMarker, 2 );
    SW_EXPECT_EQUAL( 6u, report._lastCompletedID );
    SW_EXPECT_EQUAL( 1u, report._inFlightCount );
    SW_EXPECT_EQUAL( 7u, report._arrInFlightID[0] );
}

/**
 * @brief [GPUBreadcrumbsTest] 시작 칸과 끝 칸이 같은 패스면 돌던 패스가 없다(패스 사이에서 잃었다)
 */
SW_TEST_CASE( GPUBreadcrumbsTest, ParseCompletedPassIsNotInFlight )
{
    const uint32                 arrMarker[] = { 9u, 9u | GPUBreadcrumbs::kEndMarkerBit };
    const GPUBreadcrumbs::Report report      = GPUBreadcrumbsTestAccess::parse( arrMarker, 2 );
    SW_EXPECT_EQUAL( 9u, report._lastCompletedID );
    SW_EXPECT_EQUAL( 0u, report._inFlightCount );
}

/**
 * @brief [GPUBreadcrumbsTest] Vulkan 꼴(단계마다 하나, 같은 값이 겹친다) — 0 과 중복은 건너뛰고, 끝 표지가 없으면 끝난 패스가 없다
 */
SW_TEST_CASE( GPUBreadcrumbsTest, ParseSkipsZeroAndDuplicates )
{
    const uint32                 arrMarker[] = { 0u, 3u, 3u, 4u };
    const GPUBreadcrumbs::Report report      = GPUBreadcrumbsTestAccess::parse( arrMarker, 4 );
    SW_EXPECT_EQUAL( 0u, report._lastCompletedID );
    SW_EXPECT_EQUAL( 2u, report._inFlightCount );
    SW_EXPECT_EQUAL( 3u, report._arrInFlightID[0] );
    SW_EXPECT_EQUAL( 4u, report._arrInFlightID[1] );

    const GPUBreadcrumbs::Report empty = GPUBreadcrumbsTestAccess::parse( nullptr, 0 );
    SW_EXPECT_EQUAL( 0u, empty._lastCompletedID );
    SW_EXPECT_EQUAL( 0u, empty._inFlightCount );
}

SW_TEST_FILE_END()
