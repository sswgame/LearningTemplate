// ComponentStateCodecTest — 코덱 표: 정적 등록 길은 형식 이름으로 올라 같은 이름이 두 번 오면 거절 로그를 남기고 먼저 것을 둔다. 게임 인스턴스 길(`add`)은 이름 없이 올라 겹치지 않는다.
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneComponent.h"

using namespace sw;

namespace
{
    struct ComponentStateCodecTestUtil
    {
        static constexpr const utf8* kProbeName = "ComponentStateCodecTestProbe";

        static void                write( Component& /*component*/, vector<uint8>& outBytes ) { outBytes.clear(); }
        static void                restore( Component& /*component*/, vector<uint8>&& /*bytes*/ ) {}
        static ComponentStateCodec makeCodec() { return ComponentStateCodec{ kProbeName, &SceneComponent::StaticType, &write, &restore }; }
    };
} // namespace

/** @brief [ComponentStateCodecTest] 같은 형식 이름의 코덱을 정적 등록 길로 두 번 올리면 공용 겹침 로그를 남기고 거절한다. 먼저 오른 코덱이 남는다 */
SW_TEST_CASE( ComponentStateCodecTest, DuplicateTypeNameIsRejectedWithLog )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const ComponentStateCodec first  = ComponentStateCodecTestUtil::makeCodec();
    const ComponentStateCodec second = ComponentStateCodecTestUtil::makeCodec();
    SW_EXPECT_TRUE( NamedEntryRegistry<ComponentStateCodec>::registerEntry( &first ) );
    SW_EXPECT_FALSE( NamedEntryRegistry<ComponentStateCodec>::registerEntry( &second ) );
    SW_EXPECT_TRUE( ComponentStateCodec::getEntries().findByName( ComponentStateCodecTestUtil::kProbeName ) == &first );
    SW_EXPECT_TRUE( ComponentStateCodec::add( &second ) ); // 게임 인스턴스 길은 이름 없이 올라 겹침을 보지 않는다
    ComponentStateCodec::remove( &second );
    NamedEntryRegistry<ComponentStateCodec>::unregisterEntry( &first );
}
