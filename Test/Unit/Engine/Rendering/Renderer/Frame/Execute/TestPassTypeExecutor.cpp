#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPassTypeExecutor )

// 패스 종류 → 실행 원형. 종류의 줄(XML)이 원형을 이름으로 고르고(`_executor`) 원형의 .cpp 가 그 이름을 등록부에 올린다. 원형을 가질 종류는 패스 종류 표의 범위(뷰 · 프레임)가 정한다.

using namespace sw;

namespace
{
    /** @brief 등록부 검사에 올리는 원형입니다(불리지 않고 줄을 채우기만 한다). */
    void recordNothing( const ViewPassExecuteContext& /*pass*/ )
    {
    }

    /** @brief 종류마다 푼 실행 원형을 보는 테스트 창구입니다(`findPassExecutor` 의 `FUNCTION( TestCallable )` 를 부른다). */
    struct PassTypeExecutorTestAccess
    {
        static constexpr const utf8* kFindPassExecutor = "findPassExecutor";

        static FrameGraphExecutor::PassExecutor findViewPassExecutor( const hashed_string& type )
        {
            return test::ReflectedMethod<FrameGraphExecutor::PassExecutor( const hashed_string& )>::callStatic<FrameGraphExecutor>( kFindPassExecutor, type );
        }
        static FramePassExecutor::PassExecutor findFramePassExecutor( const hashed_string& type )
        {
            return test::ReflectedMethod<FramePassExecutor::PassExecutor( const hashed_string& )>::callStatic<FramePassExecutor>( kFindPassExecutor, type );
        }
    };
} // namespace

/**
 * @brief [PassTypeExecutorTest] 배포 표의 모든 패스 종류가 범위에 맞는 실행 원형을 가진다: 뷰 패스는 뷰 원형, 프레임 패스는 프레임 원형, 내부 슬롯은 없다.
 * @details 종류의 줄은 데이터(`engine/render/pass_types/default.passtypes.xml`)라 원형 이름의 오타를 컴파일이 잡지 못한다 — 이 테스트가 GPU 없이 모든 줄을 본다(실행은 없는 원형에서 오류로 멈춘다).
 *          변이: 뷰 패스 종류의 줄에서 `_executor` 를 등록되지 않은 이름으로 바꾸거나 원형의 .cpp 에서 등록 줄을 빼면 첫 기대가, 프레임 패스 종류에서 그러면 둘째 기대가 진다.
 */
SW_TEST_CASE( PassTypeExecutorTest, EveryTypeHasCellForItsScope )
{
    const vector<RenderPassTypeInfo>& listType = RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType;
    SW_REQUIRE_TRUE( listType.empty() == false );
    for ( const RenderPassTypeInfo& info : listType )
    {
        const hashed_string type{ info.getName() };
        SW_EXPECT_EQUAL( info.isViewPass(), PassTypeExecutorTestAccess::findViewPassExecutor( type ) != nullptr );
        SW_EXPECT_EQUAL( info.isFramePass(), PassTypeExecutorTestAccess::findFramePassExecutor( type ) != nullptr );
    }
}

/**
 * @brief [PassTypeExecutorTest] 원형은 제 등록 줄 하나로 오르고 내린다 — 실행기를 고치지 않고 이름(대소문자 무시)으로 찾히며, 등록부는 문맥(뷰 · 프레임)마다 따로다
 * @details 새 원형을 더할 때 고치는 곳이 그 원형의 파일 하나임을 본다. 변이: `PassExecutorRegistration::find` 가 이름을 못 찾았을 때 첫 줄을 돌려주면 첫 · 마지막 기대가,
 *          두 문맥이 한 등록부를 쓰면 넷째 기대가 진다.
 */
SW_TEST_CASE( PassTypeExecutorTest, ExecutorIsFoundByItsOwnRegistration )
{
    static constexpr HashedNameLiteral kProbe{ "PassTypeExecutorTestProbe" };
    SW_EXPECT_TRUE( ViewPassExecutorRegistration::find( kProbe ) == nullptr );
    {
        const ViewPassExecutorRegistration probe{ kProbe._pName, &recordNothing };
        SW_EXPECT_TRUE( ViewPassExecutorRegistration::find( kProbe ) == &recordNothing );
        SW_EXPECT_TRUE( ViewPassExecutorRegistration::find( hashed_string{ "passtypeexecutortestprobe" } ) == &recordNothing );
        SW_EXPECT_TRUE( FramePassExecutorRegistration::find( kProbe ) == nullptr );
    }
    SW_EXPECT_TRUE( ViewPassExecutorRegistration::find( kProbe ) == nullptr );
}

/**
 * @brief [PassTypeExecutorTest] 종류의 줄이 원형을 고른다 — 이름을 적으면 그 이름의 원형, 적지 않은 일반 풀스크린 종류는 일반 풀스크린 원형, 범위 밖 종류는 없다
 * @details 변이: `FrameGraphExecutor::findPassExecutor` 가 범위(`isViewPass`)를 보지 않으면 넷째 기대가, 일반 풀스크린 깃발이 줄의 이름보다 앞서면 둘째 기대가 진다.
 */
SW_TEST_CASE( PassTypeExecutorTest, TypeRowPicksExecutorByNameOrGenericFlag )
{
    const FrameGraphExecutor::PassExecutor genericFullscreen = ViewPassExecutorRegistration::find( ViewPassExecuteContext::kGenericFullscreenExecutor );
    SW_REQUIRE_TRUE( genericFullscreen != nullptr );
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findViewPassExecutor( "Bloom" ) == genericFullscreen ); // 이름 없음 + GenericFullscreen
    const FrameGraphExecutor::PassExecutor tonemap = PassTypeExecutorTestAccess::findViewPassExecutor( "Tonemap" );
    SW_EXPECT_TRUE( tonemap != nullptr && tonemap != genericFullscreen ); // 깃발이 있어도 이름을 적으면 이름의 원형으로 돈다
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findViewPassExecutor( "SceneColorCopy" ) == ViewPassExecutorRegistration::find( hashed_string{ "copy" } ) );
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findViewPassExecutor( "GPUCull" ) == nullptr ); // 프레임 패스는 뷰 실행기의 것이 아니다
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findFramePassExecutor( "GPUCull" ) != nullptr );
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findFramePassExecutor( "Decal" ) == nullptr );
    SW_EXPECT_TRUE( PassTypeExecutorTestAccess::findFramePassExecutor( "InstanceSort" ) == nullptr ); // 내부 슬롯은 어느 실행기의 것도 아니다
}

/**
 * @brief [PassTypeExecutorTest] 일반 지오메트리 원형 하나가 줄의 칸만으로 여러 종류를 그린다 — 그 원형을 고른 줄은 씬 메시를 그리고, 여는 타깃이 깊이뿐이거나 선언한 컬러 출력이다
 * @details 원형은 타깃을 줄의 깃발로 고른다(`DepthOnly` 면 깊이만, 아니면 선언한 컬러 출력 모두). 둘 다 아닌 줄은 열 타깃이 없어 아무것도 그리지 않는다.
 *          변이: 표의 Distortion 줄에서 `DrawsDeclaredColor` 를 빼면 셋째 기대가, 아래 다섯 종류 가운데 하나의 `_executor` 를 제 이름으로 되돌리면 첫 기대가 진다(그 이름의 원형은 없다 — 뷰 원형 검사도 진다).
 */
SW_TEST_CASE( PassTypeExecutorTest, GeometryExecutorDrawsTypesByTheirRow )
{
    const FrameGraphExecutor::PassExecutor geometry = ViewPassExecutorRegistration::find( hashed_string{ "Geometry" } );
    SW_REQUIRE_TRUE( geometry != nullptr );
    for ( const hashed_string type : std::initializer_list<hashed_string>{ "DepthPrepass", "MeshOutline", "MeshOutlineDepth", "Distortion", "WeightedTransparent" } )
    {
        SW_EXPECT_TRUE_MSG( PassTypeExecutorTestAccess::findViewPassExecutor( type ) == geometry, type.c_str() );
    }
    for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
    {
        if ( PassTypeExecutorTestAccess::findViewPassExecutor( hashed_string{ info.getName() } ) != geometry )
            continue;
        SW_EXPECT_TRUE_MSG( info.shouldDrawSceneMeshes(), info.getName() );
        SW_EXPECT_TRUE_MSG( info.isDepthOnly() || info.usesDeclaredColor(), info.getName() );
    }
}

SW_TEST_FILE_END()
