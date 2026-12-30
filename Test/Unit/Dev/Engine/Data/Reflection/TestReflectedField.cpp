#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Data/Reflection/ReflectedField.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestReflectedField )

using namespace sw;

/** @brief [ReflectedFieldTest] 올라온 모듈의 `ReflectedField` 상수가 모두 풀린다 — 이름이 바뀐 칸이나 다른 형식으로 읽는 칸이 있으면 치명 오류로 멈춘다 */
SW_TEST_CASE( ReflectedFieldTest, EveryConstantResolves )
{
    SW_REQUIRE_TRUE( ReflectedFieldEntry::getEntries().getItems().empty() == false );
    ReflectedFieldEntry::resolveAll();
}

/** @brief [ReflectedFieldTest] 칸과 다른 내장 형식으로 읽는 상수를 가려낸다 */
SW_TEST_CASE( ReflectedFieldTest, TypeMismatchIsDescribed )
{
    ReflectedFieldEntry entry{ "_activeMeshCount", &ReflectedFieldRead::findTypeInfo<AnimationSubsystem>, ReflectBuiltinOf<uint32>::kIndex };
    SW_EXPECT_TRUE( entry.describeTypeMismatch().empty() );
    entry._builtinIndex = ReflectBuiltinOf<float32>::kIndex;
    SW_EXPECT_FALSE( entry.describeTypeMismatch().empty() );
}

SW_TEST_FILE_END()
