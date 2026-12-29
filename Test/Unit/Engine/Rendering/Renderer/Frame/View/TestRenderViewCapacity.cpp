#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRenderViewCapacity )

// 추가 뷰 자리 수(RN-16) — 설정 파일(EngineConfig `_render._maxExtraViewCount`)이 정본이고, 구조 상한(`kExtraRenderViewCapacity`)을 넘거나 0 이면 쓰지 않는다.

using namespace sw;

namespace
{
    /** @struct RenderViewCollectorTestAccess @brief `RenderViewCollector` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderViewCollectorTestAccess
    {
        static constexpr const utf8* kIsValidMaxExtraViewCount = "isValidMaxExtraViewCount";

        static bool isValidMaxExtraViewCount( uint32 count ) { return test::ReflectedMethod<bool( uint32 )>::callStatic<RenderViewCollector>( kIsValidMaxExtraViewCount, count ); }
    };
} // namespace

/** @brief [RenderViewCapacityTest] 자리 수는 1 ~ 구조 상한만 받는다(0 은 빠진 값이다 — 기본값으로 대신하지 않는다) */
SW_TEST_CASE( RenderViewCapacityTest, MaxExtraViewCountRange )
{
    SW_EXPECT_FALSE( RenderViewCollectorTestAccess::isValidMaxExtraViewCount( 0 ) );
    SW_EXPECT_TRUE( RenderViewCollectorTestAccess::isValidMaxExtraViewCount( 1 ) );
    SW_EXPECT_TRUE( RenderViewCollectorTestAccess::isValidMaxExtraViewCount( kExtraRenderViewCapacity ) );
    SW_EXPECT_FALSE( RenderViewCollectorTestAccess::isValidMaxExtraViewCount( kExtraRenderViewCapacity + 1 ) );
}

/** @brief [RenderViewCapacityTest] 엔진 설정의 자리 수가 범위 안이고 수집 · 렌더러가 같은 값을 읽는다 */
SW_TEST_CASE( RenderViewCapacityTest, MaxExtraViewCountComesFromEngineConfig )
{
    const uint32 configured = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._maxExtraViewCount;
    SW_EXPECT_TRUE( RenderViewCollectorTestAccess::isValidMaxExtraViewCount( configured ) );
    SW_EXPECT_EQUAL( configured, RenderViewCollector::getMaxExtraViewCount() );
}

SW_TEST_FILE_END()
