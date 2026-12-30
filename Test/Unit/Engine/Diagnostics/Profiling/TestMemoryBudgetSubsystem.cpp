// MemoryBudgetSubsystem — 예산 표 읽기 · 거절(모르는 태그 · 키 · 중복 · 0 크기 · 옛 배열 꼴, 거절하면 하나도 걸지 않는다), 플랫폼 덮어쓰기의 태그 단위 합치기, 엔진 설정의 예산 표가 걸리는지.
#include "pch.h"

#include "Core/Diagnostics/MemoryProfiler.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"
#include "Engine/Diagnostics/Profiling/MemoryBudgetSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMemoryBudgetSubsystem )

using namespace sw;

namespace
{
    /** @struct MemoryBudgetSubsystemTestAccess @brief `MemoryBudgetSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryBudgetSubsystemTestAccess
    {
        static constexpr const utf8* kApplyBudget = "applyBudget";

        static void applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler ) { test::ReflectedMethod<void( const MemoryBudgetSettings&, MemoryProfiler& )>::callStatic<MemoryBudgetSubsystem>( kApplyBudget, budget, profiler ); }
    };
} // namespace

// 프로파일러는 initialize 하지 않는다 — 엔진의 활성 프로파일러 · 할당 추적기 자리를 건드리지 않고 예산 칸만 쓴다.

namespace
{
    /** @brief 예산 JSON(`_memoryBudget` 섹션 모양)을 엔진 설정과 같은 읽기(`ConfigSubsystem::parseConfig`)로 검사해 겁니다. 실패하면 아무 예산도 바꾸지 않는다. */
    expected<void> applyBudgetJSON( string_view jsonText, MemoryProfiler& profiler )
    {
        const expected<MemoryBudgetSettings> budget = ConfigSubsystem::parseConfig<MemoryBudgetSettings>( jsonText, "MemoryBudget" );
        if ( budget.has_value() == false )
            return sw::unexpected( budget.error() );
        MemoryBudgetSubsystemTestAccess::applyBudget( *budget, profiler );
        return {};
    }
} // namespace

/**
 * @brief [MemoryBudgetSubsystemTest] 예산 표를 읽어 태그마다 바이트로 걸고, 표에 없는 태그의 예산은 지운다
 */
SW_TEST_CASE( MemoryBudgetSubsystemTest, AppliesBudgetsFromJSON )
{
    MemoryProfiler profiler;
    profiler.setBudget( MemoryTag::Physics, 123 ); // 표에 없으니 지워진다

    SW_REQUIRE_TRUE( applyBudgetJSON( R"({ "_mapBudget": { "Texture": { "_megabytes": 2 }, "UI": { "_megabytes": 0.5 } } })", profiler ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 2 } * 1024 * 1024, profiler.getBudget( MemoryTag::Texture ) );
    SW_EXPECT_EQUAL( uint64{ 512 * 1024 }, profiler.getBudget( MemoryTag::UI ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, profiler.getBudget( MemoryTag::Physics ) );
}

/**
 * @brief [MemoryBudgetSubsystemTest] 모르는 태그 · 같은 태그 두 번 · 0 크기는 오류 글로 거절하고, 그때는 예산을 하나도 바꾸지 않는다
 */
SW_TEST_CASE( MemoryBudgetSubsystemTest, RejectsMalformedBudgetsWithoutApplyingAny )
{
    SW_EXPECT_LOG( "JSON.ParseError" );       // 대소문자만 다른 두 키는 파싱이 막는다(키는 대소문자를 무시한다)
    SW_EXPECT_LOG( "Serialization.NotRead" ); // 파싱이 막힌 문서는 설정 읽기도 거절한다
    MemoryProfiler profiler;
    profiler.setBudget( MemoryTag::Mesh, 777 );

    const utf8* const arrBadJSON[] = {
        R"({ "_mapBudget": { "Textures": { "_megabytes": 1 } } })",
        R"({ "_mapBudget": { "Mesh": { "_megabytes": 1 }, "MESH": { "_megabytes": 2 } } })", // 태그 이름은 대소문자를 무시한다
        R"({ "_mapBudget": { "Texture": { "_megabytes": 0 } } })",
    };
    for ( const utf8* pJSON : arrBadJSON )
    {
        const expected<void> applied = applyBudgetJSON( pJSON, profiler );
        SW_EXPECT_FALSE_MSG( applied.has_value(), pJSON );
        SW_EXPECT_EQUAL( uint64{ 777 }, profiler.getBudget( MemoryTag::Mesh ) );
    }
}

/**
 * @brief [MemoryBudgetSubsystemTest] 모르는 키와 옛 배열 꼴(`_listBudget`)은 설정 읽기가 그 키를 알리고 거절한다
 */
SW_TEST_CASE( MemoryBudgetSubsystemTest, RejectsUnknownKey )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    MemoryProfiler profiler;
    profiler.setBudget( MemoryTag::Mesh, 777 );
    SW_EXPECT_FALSE( applyBudgetJSON( R"({ "_mapBudget": { "Texture": { "_megabytes": 1, "_limit": 2 } } })", profiler ).has_value() );
    SW_EXPECT_FALSE( applyBudgetJSON( R"({ "_listBudget": [ { "_tag": "Texture", "_megabytes": 1 } ] })", profiler ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 777 }, profiler.getBudget( MemoryTag::Mesh ) );
}

/**
 * @brief [MemoryBudgetSubsystemTest] 플랫폼 덮어쓰기가 태그 하나의 예산만 바꾸고 바탕의 다른 태그 예산은 그대로 둔다
 */
SW_TEST_CASE( MemoryBudgetSubsystemTest, PlatformOverrideChangesOneTagOnly )
{
    string merged;
    SW_REQUIRE_TRUE( PlatformConfigOverride::apply( R"({ "_mapBudget": { "Texture": { "_megabytes": 2 }, "UI": { "_megabytes": 1 } } })",
                                                    R"({ "_mapBudget": { "Texture": { "_megabytes": 4 } } })", "test override", merged ) );
    MemoryProfiler profiler;
    SW_REQUIRE_TRUE( applyBudgetJSON( merged, profiler ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 4 * 1024 * 1024 }, profiler.getBudget( MemoryTag::Texture ) );
    SW_EXPECT_EQUAL( uint64{ 1024 * 1024 }, profiler.getBudget( MemoryTag::UI ) );
}

/**
 * @brief [MemoryBudgetSubsystemTest] 엔진 설정의 예산 표(`EngineConfig::_memoryBudget`)가 텍스처 예산을 건다
 */
SW_TEST_CASE( MemoryBudgetSubsystemTest, EngineConfigBudgetApplies )
{
    MemoryProfiler profiler;
    MemoryBudgetSubsystemTestAccess::applyBudget( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._memoryBudget, profiler );
    SW_EXPECT_TRUE( profiler.getBudget( MemoryTag::Texture ) > 0 );
}

SW_TEST_FILE_END()
