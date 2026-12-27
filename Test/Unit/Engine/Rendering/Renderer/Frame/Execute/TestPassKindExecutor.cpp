#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPassKindExecutor )

// 패스 종류 → 실행 함수. 종류의 줄이 실행 원형을 이름으로 고르고(`executor`) 실행기의 원형 표가 그 이름을 함수로 푼다. 칸을 가질 종류는 패스 종류 표의 범위(뷰 · 프레임)가 정한다.

using namespace sw;

namespace
{
    /** @brief 원형 표 검사에 넣는 실행기입니다(함수는 불리지 않고 칸을 채우기만 한다). */
    struct PassExecutorTableProbe
    {
        void run() {}
    };
    using ProbeTable = PassExecutorTable<void ( PassExecutorTableProbe::* )()>;

    // 원형 표가 틀린 표를 무효로 답하는지 컴파일 때 본다. 범위는 상자 볼륨을 그리는 종류 하나(Decal — 원형 이름 "Decal")로 좁힌다.
    // 변이: `PassExecutorTable::make` 에서 겹친 이름 · 쓰이지 않는 줄 · 못 찾은 이름 검사를 하나 빼면 그 줄의 static_assert 가 멈춘다.
    constexpr ProbeTable::Row kArrOnlyDecal[]{ { "Decal", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrDuplicate[]{ { "Decal", &PassExecutorTableProbe::run }, { "Decal", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrUnusedRow[]{ { "Decal", &PassExecutorTableProbe::run }, { "Sky", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrUnknown[]{ { "Sky", &PassExecutorTableProbe::run } };
    static_assert( ProbeTable::make( kArrOnlyDecal, &RenderPassKindInfo::usesBoxVolume )._bValid, "줄이 적은 이름이 표에 있으면 유효하다" );
    static_assert( ProbeTable::make( kArrDuplicate, &RenderPassKindInfo::usesBoxVolume )._bValid == false, "원형 이름이 겹치면 무효다" );
    static_assert( ProbeTable::make( kArrUnusedRow, &RenderPassKindInfo::usesBoxVolume )._bValid == false, "아무 종류도 쓰지 않는 원형은 무효다" );
    static_assert( ProbeTable::make( kArrUnknown, &RenderPassKindInfo::usesBoxVolume )._bValid == false, "줄이 적은 이름이 표에 없으면 무효다" );
} // namespace

/** @brief 종류마다 푼 실행 함수 칸의 유무를 보는 테스트 창구입니다(`findPassExecutor` 의 `FUNCTION( DevOnly )` 를 부른다). */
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
 * @details 변이: 뷰 패스 종류의 줄에서 `executor` 를 빼거나 실행기 표에 없는 이름을 적으면 첫 기대가, 프레임 패스 종류에서 그러면 둘째 기대가 진다(같은 조건을 각 표의 static_assert 도 본다).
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
