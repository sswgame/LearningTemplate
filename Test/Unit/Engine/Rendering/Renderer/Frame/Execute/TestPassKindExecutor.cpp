#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPassKindExecutor )

// 패스 종류 → 실행 함수 표(뷰 켜짐 규칙은 FrameViewResources 의 switch 라 빠진 종류를 컴파일이 잡는다). 칸을 가질 종류는 패스 종류 표의 범위(뷰 · 프레임)가 정한다.

using namespace sw;

/** @brief 종류 → 실행 함수 표의 칸 유무를 보는 테스트 창구입니다(`findPassExecutor` 의 `FUNCTION( DevOnly )` 를 부른다). */
struct PassKindExecutorTestAccess
{
    static constexpr const utf8* kFindPassExecutor = "findPassExecutor";

    static bool hasViewPassExecutor( RenderPassKind type )
    {
        return test::ReflectedMethod<FrameRecorder::PassExecutor( RenderPassKind )>::callStatic<FrameRecorder>( kFindPassExecutor, type ) != nullptr;
    }
    static bool hasFramePassExecutor( RenderPassKind type )
    {
        return test::ReflectedMethod<FramePassRecorder::PassExecutor( RenderPassKind )>::callStatic<FramePassRecorder>( kFindPassExecutor, type ) != nullptr;
    }
};

/**
 * @brief [PassKindExecutorTest] 모든 패스 종류가 범위에 맞는 칸을 가진다: 뷰 패스는 실행 함수, 프레임 패스는 프레임 실행 함수, 내부 슬롯은 칸이 없다.
 * @details 변이: 뷰 패스 줄 하나를 표에서 빼면 첫 기대가, 프레임 패스 줄을 빼면 둘째 기대가 진다(같은 조건을 각 표의 static_assert 도 본다).
 */
SW_TEST_CASE( PassKindExecutorTest, EveryKindHasCellForItsScope )
{
    for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
    {
        const RenderPassKind      type = static_cast<RenderPassKind>( index );
        const RenderPassKindInfo& info = RenderPassKindInfo::find( type );
        SW_EXPECT_EQUAL( info.isViewPass(), PassKindExecutorTestAccess::hasViewPassExecutor( type ) );
        SW_EXPECT_EQUAL( info.isFramePass(), PassKindExecutorTestAccess::hasFramePassExecutor( type ) );
    }
}

SW_TEST_FILE_END()
