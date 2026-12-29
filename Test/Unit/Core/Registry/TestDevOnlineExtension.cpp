// DevOnlineExtension — 개발 대체물 칸이 비었을 때의 오류(대상 이름) · 걸린 동안의 값과 가짜 종류 찾기 · 구독을 놓은 뒤 다시 비는지.
#include "pch.h"

#include "Core/Registry/DevOnlineExtension.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDevOnlineExtension )

using namespace sw;

namespace
{
    /** @brief 이 파일만 거는 확장점 값입니다. */
    struct DevOnlineTestValue
    {
        DevOnlineExtension<DevOnlineTestValue>::FakeProviderType<int32> _fake{};

        static SW_DECLARE_SUBSCRIPTION_TARGET( getDevOnline, const DevOnlineTestValue );
    };

    SW_DEFINE_DEV_ONLINE_EXTENSION( DevOnlineTestValue, "DevOnlineTestValue" )
} // namespace

/** @brief [DevOnlineExtensionTest] 빈 칸은 폴백 없이 칸 이름이 든 오류이고, 건 동안만 값과 가짜 종류를 준다. 구독을 놓으면 다시 빈 칸이다 */
SW_TEST_CASE( DevOnlineExtensionTest, ValueIsVisibleOnlyWhileSubscribed )
{
    using Extension = DevOnlineExtension<DevOnlineTestValue>;

    const auto expectEmpty = []()
    {
        const expected<const DevOnlineTestValue*> missing = Extension::getOrError();
        SW_REQUIRE_FALSE( missing.has_value() );
        SW_EXPECT_TRUE( missing.error().type() == Error::Type::Unsupported );
        SW_EXPECT_TRUE( missing.error().detail() == "DevOnlineTestValue" );
        SW_EXPECT_NULL( Extension::find() );
        SW_EXPECT_NULL( Extension::findFakeType( "fake" ) );
        SW_EXPECT_FALSE( Extension::isRegistered() );
    };
    expectEmpty();

    DevOnlineTestValue value;
    value._fake._pType        = "fake";
    Subscription subscription = Extension::subscribe( &value );
    SW_EXPECT_TRUE( Extension::isRegistered() );
    const expected<const DevOnlineTestValue*> found = Extension::getOrError();
    SW_REQUIRE_TRUE( found.has_value() );
    SW_EXPECT_TRUE( *found == &value );
    SW_EXPECT_TRUE( Extension::findFakeType( "fake" ) == &value._fake );
    SW_EXPECT_NULL( Extension::findFakeType( "other" ) );

    subscription.reset();
    expectEmpty();
}

SW_TEST_FILE_END()
