#include "pch.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPassKindExecutor )

// 패스 종류 → 실행 함수. 종류의 줄(XML)이 실행 원형을 이름으로 고르고(`_executor`) 실행기의 원형 표가 그 이름을 함수로 푼다. 칸을 가질 종류는 패스 종류 표의 범위(뷰 · 프레임)가 정한다.

using namespace sw;

namespace
{
    /** @brief 원형 표 검사에 넣는 실행기입니다(함수는 불리지 않고 줄을 채우기만 한다). */
    struct PassExecutorTableProbe
    {
        void run() {}
    };
    using ProbeTable = PassExecutorTable<void ( PassExecutorTableProbe::* )()>;

    // 범위는 상자 볼륨을 그리는 종류 하나(Decal — 원형 이름 "Decal")로 좁힌다.
    constexpr ProbeTable::Row kArrOnlyDecal[]{ { "Decal", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrLowerCaseDecal[]{ { "decal", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrDuplicate[]{ { "Decal", &PassExecutorTableProbe::run }, { "decal", &PassExecutorTableProbe::run } };
    constexpr ProbeTable::Row kArrEmptyFunction[]{ { "Decal", nullptr } };
    constexpr ProbeTable::Row kArrUnknown[]{ { "Sky", &PassExecutorTableProbe::run } };
    // 변이: `PassExecutorTable::hasUniqueRows` 에서 겹친 이름 · 빈 함수 검사를 하나 빼면 그 줄의 static_assert 가 멈춘다.
    static_assert( ProbeTable::hasUniqueRows( kArrOnlyDecal ), "이름이 하나씩이고 함수가 있으면 유효하다" );
    static_assert( ProbeTable::hasUniqueRows( kArrDuplicate ) == false, "원형 이름이 겹치면(대소문자만 달라도) 무효다" );
    static_assert( ProbeTable::hasUniqueRows( kArrEmptyFunction ) == false, "함수가 빈 줄은 무효다" );
} // namespace

/** @brief 종류마다 푼 실행 함수 칸의 유무를 보는 테스트 창구입니다(`findPassExecutor` 의 `FUNCTION( DevOnly )` 를 부른다). */
struct PassKindExecutorTestAccess
{
    static constexpr const utf8* kFindPassExecutor = "findPassExecutor";

    static bool hasViewPassExecutor( hashed_string type )
    {
        return test::ReflectedMethod<FrameRecorder::PassExecutor( hashed_string )>::callStatic<FrameRecorder>( kFindPassExecutor, type ) != nullptr;
    }
    static bool hasFramePassExecutor( hashed_string type )
    {
        return test::ReflectedMethod<FramePassRecorder::PassExecutor( hashed_string )>::callStatic<FramePassRecorder>( kFindPassExecutor, type ) != nullptr;
    }
};

/**
 * @brief [PassKindExecutorTest] 배포 표의 모든 패스 종류가 범위에 맞는 실행 함수를 가진다: 뷰 패스는 실행 함수, 프레임 패스는 프레임 실행 함수, 내부 슬롯은 없다.
 * @details 종류의 줄은 데이터(`engine/render/pass_kinds/default.passkinds.xml`)라 원형 이름의 오타를 컴파일이 잡지 못한다 — 이 테스트가 GPU 없이 모든 줄을 본다(실행은 없는 원형에서 오류로 멈춘다).
 *          변이: 뷰 패스 종류의 줄에서 `_executor` 를 실행기 표에 없는 이름으로 바꾸면 첫 기대가, 프레임 패스 종류에서 그러면 둘째 기대가 진다.
 */
SW_TEST_CASE( PassKindExecutorTest, EveryKindHasCellForItsScope )
{
    const vector<RenderPassKindInfo>& listKind = RenderPassKindTable::getLoaded( engine::getSubsystem<EngineDefaultAssetsSubsystem>() )._listKind;
    SW_REQUIRE_TRUE( listKind.empty() == false );
    for ( const RenderPassKindInfo& info : listKind )
    {
        const hashed_string type{ info.getName() };
        SW_EXPECT_EQUAL( info.isViewPass(), PassKindExecutorTestAccess::hasViewPassExecutor( type ) );
        SW_EXPECT_EQUAL( info.isFramePass(), PassKindExecutorTestAccess::hasFramePassExecutor( type ) );
    }
}

/**
 * @brief [PassKindExecutorTest] 원형 표는 종류의 줄이 적은 이름(대소문자 무시)으로 함수를 찾고, 범위 밖 종류와 표에 없는 이름에는 nullptr 를 준다
 * @details 변이: `PassExecutorTable::find` 가 범위(`owns`)를 보지 않으면 셋째 기대가, 이름을 못 찾았을 때 첫 줄을 돌려주면 넷째 기대가 진다.
 */
SW_TEST_CASE( PassKindExecutorTest, TableFindsExecutorByKindRowName )
{
    const RenderPassKindInfo& decal = RenderPassKindInfo::find( "Decal" );
    SW_EXPECT_TRUE( ProbeTable::find( kArrOnlyDecal, decal, &RenderPassKindInfo::usesBoxVolume ) != nullptr );
    SW_EXPECT_TRUE( ProbeTable::find( kArrLowerCaseDecal, decal, &RenderPassKindInfo::usesBoxVolume ) != nullptr );
    SW_EXPECT_TRUE( ProbeTable::find( kArrOnlyDecal, RenderPassKindInfo::find( "Sky" ), &RenderPassKindInfo::usesBoxVolume ) == nullptr );
    SW_EXPECT_TRUE( ProbeTable::find( kArrUnknown, decal, &RenderPassKindInfo::usesBoxVolume ) == nullptr );
    // 이름을 적지 않은 종류는 기본 원형을 받을 때만 함수가 있다(일반 풀스크린).
    const RenderPassKindInfo& bloom = RenderPassKindInfo::find( "Bloom" );
    SW_EXPECT_TRUE( ProbeTable::find( kArrOnlyDecal, bloom, &RenderPassKindInfo::isViewPass ) == nullptr );
    SW_EXPECT_TRUE( ProbeTable::find( kArrOnlyDecal, bloom, &RenderPassKindInfo::isViewPass, &RenderPassKindInfo::isGenericFullscreen, &PassExecutorTableProbe::run ) != nullptr );
}

SW_TEST_FILE_END()
