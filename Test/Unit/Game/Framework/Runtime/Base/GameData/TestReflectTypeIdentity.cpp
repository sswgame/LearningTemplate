// 리플렉션 생성기의 형식 정체 표(`ReflectTypeIdentity.xxx`)가 실제 형식을 가리키는지 컴파일러에게 묻는다. 형식을 개명하고 표를 두면 여기서 컴파일이 멈춘다.
// 표가 Game 층의 `BoundAssetRef` 까지 담으므로 그 헤더 옆에 둔다.
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Animation/Scene/AnimationPhaseTaskLink.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/World/Physics/Scene/PhysicsCommandSlot.h"

#include "Foundation/Base/ComponentHandle.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestReflectTypeIdentity )

// using 선언은 클래스 템플릿을 인자 없이 가리킬 수 있어 표의 줄을 그대로 쓴다. 이름이 없으면 컴파일 오류다.
namespace identity
{
#define REGISTER_TYPE_IDENTITY( ID, Type )        using Type;
#define REGISTER_TYPE_IDENTITY_NESTED( ID, Type ) using ID = Type;
#include "Core/ReflectionSchema/ReflectTypeIdentity.xxx"
#undef REGISTER_TYPE_IDENTITY_NESTED
#undef REGISTER_TYPE_IDENTITY
} // namespace identity

/** @brief [ReflectTypeIdentityTest] 별칭으로 가려진 형식은 표에 적은 정체로 벗겨진다 — `optional` 은 `expected<T, Absent>`, 멀티캐스트 델리게이트는 구독 출처 래퍼가 감싼 구현이다 */
SW_TEST_CASE( ReflectTypeIdentityTest, AliasesResolveToTableTypes )
{
    SW_EXPECT_TRUE( ( std::is_same_v<sw::optional<int32>, identity::expected<int32, identity::Absent>> ) );
    SW_EXPECT_TRUE( ( std::is_same_v<sw::MulticastDelegate<void()>, identity::SubscriptionSourceOf<identity::MulticastDelegateImpl<void()>>> ) );
    SW_EXPECT_TRUE( ( std::is_same_v<sw::string, identity::basic_string<char>> ) );
}

SW_TEST_FILE_END()
