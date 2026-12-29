// SceneCookProcessorTest — 쿠킹 변환 등록자: 붙은 동안만 표에 있고, 거절된 등록자는 표를 건드리지 않는다(nogpu).
#include "pch.h"

#include "Dev/Engine/World/Scene/SceneCookProcessor.h"

#include "Engine/Data/Content/CookCodeDigest.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneCookProcessor )

using namespace sw;

namespace
{
    SceneCookProcessorResult transformNothing( GameObject& /*object*/, uint64 /*key*/, string_view /*outputID*/ )
    {
        return SceneCookProcessorResult::Unchanged;
    }

    CookOutputResult writeNothing( const vector<SceneCookObject>& /*listObject*/, const AbsolutePath& /*outputPath*/ )
    {
        return CookOutputResult::Skipped;
    }

    /// 쿠킹 변환으로 등록하지 않는 쿠커다. 이 이름으로 오른 변환이 없어 테스트의 등록자만 보인다.
    constexpr CookerID kUnusedCooker = CookerID::ScenePreload;
} // namespace

/**
 * @brief [SceneCookProcessorTest] 등록자가 사는 동안만 변환이 표에 있다. 필수 칸이 빈 등록자는 거절되고(로그), 사라져도 표에 남길 것도 뺄 것도 없다
 * @details 음성 대조: 등록자가 구독을 들지 않고 올리기만 하면 범위를 나간 뒤의 찾기 단언이 진다. 거절된 등록자가 이름으로 빼면 안쪽 범위 뒤의 찾기 단언이 진다(목록은 주소로 빼므로 지금은 빠질 길이 없다).
 */
SW_TEST_CASE( SceneCookProcessorTest, AutoRegisterOwnsItsRegistration )
{
    SW_EXPECT_LOG( "Registration.NullItem" );
    const utf8* const pName = CookCodeDigest::getName( kUnusedCooker );
    SW_REQUIRE_TRUE( SceneCookProcessorRegistry::find( pName ) == nullptr );
    {
        const SceneCookProcessorAutoRegister autoRegister{ kUnusedCooker, ".test.bin", "SceneComponent", &transformNothing, &writeNothing };
        const SceneCookProcessor* const   pTransform = SceneCookProcessorRegistry::find( pName );
        SW_REQUIRE_NOT_NULL( pTransform );
        SW_EXPECT_EQUAL( string( "SceneComponent" ), pTransform->_componentTypeName );
        {
            const SceneCookProcessorAutoRegister incomplete{ kUnusedCooker, ".test.bin", "SceneComponent", &transformNothing, nullptr };
        }
        SW_EXPECT_TRUE( SceneCookProcessorRegistry::find( pName ) == pTransform );
    }
    SW_EXPECT_TRUE( SceneCookProcessorRegistry::find( pName ) == nullptr );
}

SW_TEST_FILE_END()
