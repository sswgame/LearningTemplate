#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReflectionInvoke )
using namespace sw;

namespace
{
    /** @struct ReflectionInvokeTestAccess @brief `ReflectionInvoke` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectionInvokeTestAccess
    {
        static constexpr const utf8* kRegisterEventHandler = "registerEventHandler";
        static constexpr const utf8* kCanBindEventToFunction = "canBindEventToFunction";

        static Subscription registerEventHandler( const EventInfo& event, void* pInstance, const ReflectEventHandler& handler ) { return test::ReflectedMethod<Subscription( const EventInfo&, void*, const ReflectEventHandler& )>::callStatic<ReflectionInvoke>( kRegisterEventHandler, event, pInstance, handler ); }
        static bool         canBindEventToFunction( const EventInfo& event, const FunctionInfo& function ) { return test::ReflectedMethod<bool( const EventInfo&, const FunctionInfo& )>::callStatic<ReflectionInvoke>( kCanBindEventToFunction, event, function ); }
    };
} // namespace

// ReflectionInvokeTest — 이름으로 부르기 · 인자 변환 · 기본 인자 · 이벤트. 타입을 모르는 쪽(콘솔 · 비주얼 스크립팅 · 기믹 배선)이 쓰는 길.

namespace
{
    const sw::FunctionInfo* findInvokeDemoMethod( const sw::hashed_string& name )
    {
        const sw::TypeInfo* pType = sw::InvokeDemoSubject::StaticType();
        return pType != nullptr ? pType->findMethod( name, sw::TypeInfo::Scope::Own ) : nullptr;
    }
} // namespace

/**
 * @brief [ReflectionInvokeTest] 함수 정보가 인자 이름 · 정규 타입 · 기본 인자(C++ 식 그대로) · 반환 타입을 든다
 */
SW_TEST_CASE( ReflectionInvokeTest, FunctionInfoCarriesParameterNamesAndDefaults )
{
    const sw::FunctionInfo* pHeal = findInvokeDemoMethod( "heal" );
    SW_REQUIRE_NOT_NULL( pHeal );
    SW_REQUIRE_EQUAL( 2u, pHeal->getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "amount" ), pHeal->_listParameter[0]._name );
    SW_EXPECT_EQUAL( sw::string( "int32" ), pHeal->_listParameter[0]._typeName );
    SW_EXPECT_FALSE( pHeal->_listParameter[0].hasDefaultValue() );
    SW_EXPECT_EQUAL( sw::string( "multiplier" ), pHeal->_listParameter[1]._name );
    SW_EXPECT_EQUAL( sw::string( "float32" ), pHeal->_listParameter[1]._typeName );
    SW_EXPECT_EQUAL( sw::string( "1.5f" ), pHeal->_listParameter[1]._defaultValue );
    SW_REQUIRE_NOT_NULL( pHeal->_pReturnType );
    SW_EXPECT_TRUE( pHeal->_pReturnType->_pGetTypeName() == sw::hashed_string( "int32" ) );

    const sw::FunctionInfo* pDescribe = findInvokeDemoMethod( "describe" );
    SW_REQUIRE_NOT_NULL( pDescribe );
    SW_REQUIRE_EQUAL( 1u, pDescribe->getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "\"hp\"" ), pDescribe->_listParameter[0]._defaultValue );

    const sw::FunctionInfo* pSetStatus = findInvokeDemoMethod( "setStatus" );
    SW_REQUIRE_NOT_NULL( pSetStatus );
    SW_REQUIRE_EQUAL( 1u, pSetStatus->getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "SampleStatus::Moving" ), pSetStatus->_listParameter[0]._defaultValue );
    SW_EXPECT_NULL( pSetStatus->_pReturnType );
}

/**
 * @brief [ReflectionInvokeTest] 기본 인자는 파서가 값으로 평가해 싣는다 — 실수는 접미사 없는 수, 열거자는 그 값, 글은 따옴표를 벗긴 바이트, 기본 생성은 빈 글
 * @details 런타임이 C++ 식 글의 끝 글자로 짐작하면 `makeDefault()` 가 기본 생성이 되고 `Mode::Fast` 가 다른 열거형의 같은 이름과 갈리지 않는다.
 */
SW_TEST_CASE( ReflectionInvokeTest, DefaultArgumentsAreEvaluatedValues )
{
    const sw::FunctionInfo* pHeal      = findInvokeDemoMethod( "heal" );
    const sw::FunctionInfo* pDescribe  = findInvokeDemoMethod( "describe" );
    const sw::FunctionInfo* pSetStatus = findInvokeDemoMethod( "setStatus" );
    const sw::FunctionInfo* pFormat    = findInvokeDemoMethod( "formatName" );
    SW_REQUIRE_NOT_NULL( pHeal );
    SW_REQUIRE_NOT_NULL( pDescribe );
    SW_REQUIRE_NOT_NULL( pSetStatus );
    SW_REQUIRE_NOT_NULL( pFormat );
    SW_EXPECT_EQUAL( sw::string( "1.5" ), pHeal->_listParameter[1]._defaultArgument );
    SW_EXPECT_EQUAL( sw::string( "hp" ), pDescribe->_listParameter[0]._defaultArgument );
    SW_EXPECT_EQUAL( sw::string( "1" ), pSetStatus->_listParameter[0]._defaultArgument );
    SW_EXPECT_EQUAL( sw::string( "you" ), pFormat->_listParameter[0]._defaultArgument );

    sw::InvokeDemoSubject subject;
    sw::ReflectedValue    result;
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pFormat, &subject, {}, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hi:you" ), result.toText() );
}

/**
 * @brief [ReflectionInvokeTest] 인자는 인자 타입으로 바뀌어 들어가고(글 · 다른 숫자 타입), 빠진 뒤쪽 인자는 기본 인자로 찬다
 */
SW_TEST_CASE( ReflectionInvokeTest, CallConvertsArgumentsAndFillsDefaults )
{
    sw::InvokeDemoSubject   subject;
    const sw::FunctionInfo* pHeal = findInvokeDemoMethod( "heal" );
    SW_REQUIRE_NOT_NULL( pHeal );

    // 글 "10" → int32, 배율은 기본 인자 1.5f
    sw::ReflectedValue result;
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, &subject, { sw::ReflectedValue::makeText( "10" ) }, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( 115, subject._hp );
    const int32* pResult = result.findValue<int32>();
    SW_REQUIRE_NOT_NULL( pResult );
    SW_EXPECT_EQUAL( 115, *pResult );

    // float64 4.0(소수부 없음) → int32, int32 2 → float32
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, &subject, { sw::ReflectedValue::make( 4.0 ), sw::ReflectedValue::make( int32{ 2 } ) }, &result ) ==
                    sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( 123, subject._hp );

    // 반환 글
    const sw::FunctionInfo* pDescribe = findInvokeDemoMethod( "describe" );
    SW_REQUIRE_NOT_NULL( pDescribe );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pDescribe, &subject, {}, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hp:123" ), result.toText() );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pDescribe, &subject, { "life" }, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "life:123" ), result.toText() );
}

/**
 * @brief [ReflectionInvokeTest] 열거형 인자는 이름 글 · 같은 열거형 · 알려진 숫자로 받고, 기본 인자(`SampleStatus::Moving`)도 읽는다
 */
SW_TEST_CASE( ReflectionInvokeTest, EnumArgumentReadsNameValueAndDefault )
{
    sw::InvokeDemoSubject   subject;
    const sw::FunctionInfo* pSetStatus = findInvokeDemoMethod( "setStatus" );
    SW_REQUIRE_NOT_NULL( pSetStatus );

    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pSetStatus, &subject, {} ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_TRUE( subject._status == sw::SampleStatus::Moving );

    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pSetStatus, &subject, { "Attacking" } ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_TRUE( subject._status == sw::SampleStatus::Attacking );

    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pSetStatus, &subject, { sw::ReflectedValue::make( sw::SampleStatus::Idle ) } ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_TRUE( subject._status == sw::SampleStatus::Idle );

    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pSetStatus, &subject, { sw::ReflectedValue::make( int32{ 1 } ) } ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_TRUE( subject._status == sw::SampleStatus::Moving );

    // 모르는 이름 · 모르는 값은 거절하고 값을 건드리지 않는다
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pSetStatus, &subject, { "Flying" } ) == sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pSetStatus, &subject, { sw::ReflectedValue::make( int32{ 9 } ) } ) == sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_TRUE( subject._status == sw::SampleStatus::Moving );
}

/**
 * @brief [ReflectionInvokeTest] 시간 길이 인자는 단위를 붙인 나노초 글(`200000000ns`, 콘솔 `exec` 의 꼴)로 받고, 단위 없는 수는 거절한다
 */
SW_TEST_CASE( ReflectionInvokeTest, DurationArgumentReadsNanosecondText )
{
    sw::TaskValue value;
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::makeText( "200000000ns" ), sw::ReflectBuiltinIndex::kDuration, value ) );
    const sw::Duration* pDuration = value.getPointer<sw::Duration>();
    SW_REQUIRE_NOT_NULL( pDuration );
    SW_EXPECT_TRUE( *pDuration == sw::Duration::fromMilliseconds( 200 ) );
    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::makeText( "0.2" ), sw::ReflectBuiltinIndex::kDuration, value ) );
    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( int32{ 200 } ), sw::ReflectBuiltinIndex::kDuration, value ) );
}

/**
 * @brief [ReflectionInvokeTest] uint64 2^63 은 int64 에 담기지 않아 거절한다(int64 max 를 float64 로 바꾸면 2^63 이라 닫힌 상한이면 `INT64_MIN` 으로 접혔다)
 */
SW_TEST_CASE( ReflectionInvokeTest, IntegerConversionRejectsTwoToThe63IntoInt64 )
{
    sw::TaskValue value;
    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( uint64{ 1 } << 63 ), sw::ReflectBuiltinIndex::kint64, value ) );
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( uint64{ 1 } << 62 ), sw::ReflectBuiltinIndex::kint64, value ) );
    const int64* pValue = value.getPointer<int64>();
    SW_REQUIRE_NOT_NULL( pValue );
    SW_EXPECT_EQUAL( *pValue, int64{ 1 } << 62 );
}

/**
 * @brief [ReflectionInvokeTest] 64 비트 정수의 경계값은 정수끼리 견줘 받는다 — int64 max, uint64 의 위쪽 절반(값 · 글), 범위 밖은 거절한다
 * @details float64 로 견주면 int64 max 가 2^63 으로 올라 거절되고, uint64 2^63 위의 값은 어느 정수로도 넘어가지 않았다.
 */
SW_TEST_CASE( ReflectionInvokeTest, IntegerConversionKeepsSixtyFourBitBounds )
{
    constexpr int64  kInt64Max  = std::numeric_limits<int64>::max();
    constexpr uint64 kUint64Max = std::numeric_limits<uint64>::max();
    sw::TaskValue    value;
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( kInt64Max ), sw::ReflectBuiltinIndex::kint64, value ) );
    SW_REQUIRE_NOT_NULL( value.getPointer<int64>() );
    SW_EXPECT_EQUAL( kInt64Max, *value.getPointer<int64>() );
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::makeText( "9223372036854775807" ), sw::ReflectBuiltinIndex::kint64, value ) );
    SW_EXPECT_EQUAL( kInt64Max, *value.getPointer<int64>() );

    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( kUint64Max ), sw::ReflectBuiltinIndex::kuint64, value ) );
    SW_REQUIRE_NOT_NULL( value.getPointer<uint64>() );
    SW_EXPECT_EQUAL( kUint64Max, *value.getPointer<uint64>() );
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::makeText( "18446744073709551615" ), sw::ReflectBuiltinIndex::kuint64, value ) );
    SW_EXPECT_EQUAL( kUint64Max, *value.getPointer<uint64>() );
    SW_REQUIRE_TRUE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( kUint64Max ), sw::ReflectBuiltinIndex::kstring, value ) );
    SW_REQUIRE_NOT_NULL( value.getPointer<sw::string>() );
    SW_EXPECT_EQUAL( sw::string( "18446744073709551615" ), *value.getPointer<sw::string>() );

    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( kUint64Max ), sw::ReflectBuiltinIndex::kint64, value ) );
    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::make( int64{ -1 } ), sw::ReflectBuiltinIndex::kuint64, value ) );
    SW_EXPECT_FALSE( sw::ReflectBuiltinInfo::convertToBuiltin( sw::ReflectedValue::makeText( "18446744073709551616" ), sw::ReflectBuiltinIndex::kuint64, value ) );
}

/**
 * @brief [ReflectionInvokeTest] 넘길 수 없는 인자는 부르지 않고 이유를 돌려준다(조용히 0 이나 깎은 값으로 부르지 않는다)
 */
SW_TEST_CASE( ReflectionInvokeTest, CallRejectsArgumentsItCannotPass )
{
    sw::InvokeDemoSubject   subject;
    const sw::FunctionInfo* pHeal = findInvokeDemoMethod( "heal" );
    SW_REQUIRE_NOT_NULL( pHeal );

    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, &subject, {} ) == sw::ReflectCallResult::MissingArgument );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pHeal, &subject, { "1", "2", "3" } ) == sw::ReflectCallResult::TooManyArguments );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pHeal, &subject, { "ten" } ) == sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, &subject, { sw::ReflectedValue::make( 2.5f ) } ) == sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, &subject, { sw::ReflectedValue::make( int64{ 1 } << 40 ) } ) == sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pHeal, nullptr, { sw::ReflectedValue::make( int32{ 1 } ) } ) == sw::ReflectCallResult::NullInstance );
    SW_EXPECT_EQUAL( 100, subject._hp );

    const sw::TypeInfo* pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callByName( *pType, &subject, "noSuchFunction", {} ) == sw::ReflectCallResult::NotBound );
}

/**
 * @brief [ReflectionInvokeTest] 글 인자의 앞 몇 개를 건너뛰고 부른다 — 건너뛸 수가 글 수와 같으면 인자 없이, 더 크면 단언하고 인자 없이 부른다(감사 AD)
 * @details 건너뛸 수가 글 수보다 클 때 뺄셈이 감겨 `reserve` 가 터무니없는 크기를 잡았다.
 */
SW_TEST_CASE( ReflectionInvokeTest, CallWithTextSkipsLeadingTexts )
{
    sw::InvokeDemoSubject   subject;
    const sw::FunctionInfo* pDescribe = findInvokeDemoMethod( "describe" );
    SW_REQUIRE_NOT_NULL( pDescribe );

    sw::ReflectedValue result;
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pDescribe, &subject, { "object", "life" }, &result, 1 ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "life:100" ), result.toText() );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pDescribe, &subject, { "object" }, &result, 1 ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hp:100" ), result.toText() ); // 넘길 글이 없어 기본 인자로 찬다

    const sw::test::ScopedAssertCapture capture;
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pDescribe, &subject, { "object" }, &result, 5 ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hp:100" ), result.toText() );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

/**
 * @brief [ReflectionInvokeTest] 글 뷰 인자는 인자 변환이 담은 글을 가리켜 받고(글 · 기본 인자), 기본값 있는 델리게이트 인자는 반사 인자에서 빠져 C++ 기본값으로 불린다
 * @details 변이: 호출기가 담긴 string 을 string_view 로 읽으면(`args.get<string_view>`) 글이 깨지고, 델리게이트 인자가 목록에 남으면 인자 수가 2 다.
 */
SW_TEST_CASE( ReflectionInvokeTest, TextViewArgumentAndOmittedCallable )
{
    sw::InvokeDemoSubject   subject;
    const sw::FunctionInfo* pFormatName = findInvokeDemoMethod( "formatName" );
    SW_REQUIRE_NOT_NULL( pFormatName );
    SW_REQUIRE_EQUAL( 1u, pFormatName->getParameterCount() );
    SW_REQUIRE_NOT_NULL( pFormatName->_listParameter[0]._pType );
    SW_EXPECT_TRUE( pFormatName->_listParameter[0]._pType->_pGetTypeName() == sw::hashed_string( "string" ) );

    sw::ReflectedValue result;
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pFormatName, &subject, { "a long name that does not fit a small string buffer" }, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hi:a long name that does not fit a small string buffer" ), result.toText() );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::call( *pFormatName, &subject, {}, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "hi:you" ), result.toText() );

    const sw::FunctionInfo* pHealThen = findInvokeDemoMethod( "healThen" );
    SW_REQUIRE_NOT_NULL( pHealThen );
    SW_REQUIRE_EQUAL( 1u, pHealThen->getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "amount" ), pHealThen->_listParameter[0]._name );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pHealThen, &subject, { "5" }, &result ) == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( 105, subject._hp );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::callWithText( *pHealThen, &subject, { "5", "extra" } ) == sw::ReflectCallResult::TooManyArguments );
}

/**
 * @brief [ReflectionInvokeTest] 멀티캐스트 델리게이트 PROPERTY 는 이벤트로 등록된다 — 인자 이름 · 타입 · 표시 메타, 프로퍼티 목록에는 없다
 */
SW_TEST_CASE( ReflectionInvokeTest, MulticastDelegatePropertyIsReflectedAsEvent )
{
    const sw::TypeInfo* pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::EventInfo* pEvent = pType->findEvent( "_onHpChanged" );
    SW_REQUIRE_NOT_NULL( pEvent );
    SW_REQUIRE_EQUAL( 2u, pEvent->getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "newHp" ), pEvent->_listParameter[0]._name );
    SW_EXPECT_EQUAL( sw::string( "int32" ), pEvent->_listParameter[0]._typeName );
    SW_EXPECT_EQUAL( sw::string( "reason" ), pEvent->_listParameter[1]._name );
    SW_EXPECT_EQUAL( sw::string( "string" ), pEvent->_listParameter[1]._typeName );
    SW_EXPECT_NOT_NULL( pEvent->_listParameter[1]._pType );
    SW_EXPECT_EQUAL( sw::string( "Events" ), pEvent->_metadata->getEditor()._category );

    const sw::EventInfo* pDied = pType->findEvent( "_onDied", sw::TypeInfo::Scope::Own );
    SW_REQUIRE_NOT_NULL( pDied );
    SW_EXPECT_EQUAL( 0u, pDied->getParameterCount() );

    // 값이 아니다 — 직렬화 · 인스펙터 값 편집이 도는 프로퍼티 목록에는 없다
    SW_EXPECT_NULL( pType->findProperty( "_onHpChanged" ) );
}

/**
 * @brief [ReflectionInvokeTest] 이름으로 찾은 이벤트에 타입을 모른 채 묶고 · 부르고 · 뗀다
 */
SW_TEST_CASE( ReflectionInvokeTest, EventBindsBroadcastsAndUnbindsByName )
{
    sw::InvokeDemoSubject subject;
    const sw::TypeInfo*   pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::EventInfo* pEvent = pType->findEvent( "_onHpChanged" );
    SW_REQUIRE_NOT_NULL( pEvent );

    sw::vector<sw::ReflectedValue> listReceived;
    uint32                         callCount    = 0;
    sw::Subscription               subscription = ReflectionInvokeTestAccess::registerEventHandler( *pEvent, &subject,
                                                                                                        SW_DELEGATE_LAMBDA( sw::ReflectEventHandler, [&listReceived, &callCount]( const sw::vector<sw::ReflectedValue>& listArgument )
    {
        listReceived = listArgument;
        ++callCount;
    } ) );
    SW_REQUIRE_TRUE( subscription.isActive() );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::isEventBound( *pEvent, &subject ) );

    // 네이티브 broadcast 가 리플렉션 받는 쪽에 이름 붙은 값으로 닿는다
    subject._onHpChanged.broadcast( 42, sw::string( "potion" ) );
    SW_REQUIRE_EQUAL( 1u, callCount );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listReceived.size() );
    SW_REQUIRE_NOT_NULL( listReceived[0].findValue<int32>() );
    SW_EXPECT_EQUAL( 42, *listReceived[0].findValue<int32>() );
    SW_EXPECT_EQUAL( sw::string( "potion" ), listReceived[1].toText() );

    // 리플렉션 broadcast 는 인자를 이벤트 타입으로 바꿔 네이티브 받는 쪽까지 부른다
    using HpChangedDelegate         = sw::Delegate<void( int32, const sw::string& )>;
    int32                  nativeHp = 0;
    sw::string             nativeReason;
    const sw::Subscription nativeSubscription = subject._onHpChanged.add( SW_DELEGATE_LAMBDA( HpChangedDelegate, [&nativeHp, &nativeReason]( int32 hp, const sw::string& reason )
    {
        nativeHp     = hp;
        nativeReason = reason;
    } ) );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::broadcastEvent( *pEvent, &subject, { sw::ReflectedValue::makeText( "7" ), sw::ReflectedValue::makeText( "trap" ) } ) ==
                    sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( 7, nativeHp );
    SW_EXPECT_EQUAL( sw::string( "trap" ), nativeReason );
    SW_EXPECT_EQUAL( 2u, callCount );

    // 인자가 맞지 않으면 아무도 부르지 않는다
    SW_EXPECT_TRUE( sw::ReflectionInvoke::broadcastEvent( *pEvent, &subject, { sw::ReflectedValue::makeText( "7" ) } ) == sw::ReflectCallResult::MissingArgument );
    SW_EXPECT_TRUE( sw::ReflectionInvoke::broadcastEvent( *pEvent, &subject, { sw::ReflectedValue::makeText( "x" ), sw::ReflectedValue::makeText( "y" ) } ) ==
                    sw::ReflectCallResult::ArgumentMismatch );
    SW_EXPECT_EQUAL( 2u, callCount );

    subscription.reset();
    subject._onHpChanged.broadcast( 1, sw::string( "after" ) );
    SW_EXPECT_EQUAL( 2u, callCount );
}

/**
 * @brief [ReflectionInvokeTest] 이벤트를 다른 오브젝트의 함수에 이름으로 묶는다(기믹 배선) — 넘길 수 없는 시그니처는 묶지 않고 오류를 남긴다
 */
SW_TEST_CASE( ReflectionInvokeTest, EventBindsToFunctionByName )
{
    SW_EXPECT_LOG( "Reflection.EventBindRejected" ); // 묶을 수 없는 함수 둘을 거절한다
    sw::InvokeDemoSubject source;
    sw::InvokeDemoSubject target;
    const sw::TypeInfo*   pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::EventInfo*    pEvent    = pType->findEvent( "_onHpChanged" );
    const sw::EventInfo*    pDied     = pType->findEvent( "_onDied" );
    const sw::FunctionInfo* pReportHp = findInvokeDemoMethod( "reportHp" );
    const sw::FunctionInfo* pDescribe = findInvokeDemoMethod( "describe" );
    SW_REQUIRE_NOT_NULL( pEvent );
    SW_REQUIRE_NOT_NULL( pDied );
    SW_REQUIRE_NOT_NULL( pReportHp );
    SW_REQUIRE_NOT_NULL( pDescribe );

    // (int32, string) → reportHp(int32): 앞쪽 인자만 넘긴다
    SW_EXPECT_TRUE( ReflectionInvokeTestAccess::canBindEventToFunction( *pEvent, *pReportHp ) );
    const sw::Subscription hpSubscription = sw::ReflectionInvoke::registerEventFunction( *pEvent, &source, *pType, "reportHp", &target );
    SW_REQUIRE_TRUE( hpSubscription.isActive() );
    source._onHpChanged.broadcast( 33, sw::string( "hit" ) );
    SW_EXPECT_EQUAL( 33, target._lastReported );

    // () → reportHp(int32): 넘길 인자가 없고 기본 인자도 없다 / () → setStatus(=Moving): 기본 인자로 채운다
    SW_EXPECT_FALSE( ReflectionInvokeTestAccess::canBindEventToFunction( *pDied, *pReportHp ) );
    SW_EXPECT_FALSE( sw::ReflectionInvoke::registerEventFunction( *pDied, &source, *pType, "reportHp", &target ).isActive() );
    const sw::Subscription statusSubscription = sw::ReflectionInvoke::registerEventFunction( *pDied, &source, *pType, "setStatus", &target );
    SW_EXPECT_TRUE( statusSubscription.isActive() );
    source._onDied.broadcast();
    SW_EXPECT_TRUE( target._status == sw::SampleStatus::Moving );

    // (int32, string) → describe(string): int32 를 글로 넘길 수 있다 / 없는 함수는 묶지 않는다
    SW_EXPECT_TRUE( ReflectionInvokeTestAccess::canBindEventToFunction( *pEvent, *pDescribe ) );
    SW_EXPECT_FALSE( sw::ReflectionInvoke::registerEventFunction( *pEvent, &source, *pType, "noSuchFunction", &target ).isActive() );
}

/**
 * @brief [ReflectionInvokeTest] 등록 내용 진단(`describeType`)이 인자 이름 · 기본 인자 · 이벤트를 보인다
 */
SW_TEST_CASE( ReflectionInvokeTest, DescribeTypeShowsParametersAndEvents )
{
    const sw::string text = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().describeType( "sw::InvokeDemoSubject" );
    SW_EXPECT_TRUE_MSG( text.find( "FUNCTION heal(int32 amount, float32 multiplier = 1.5f) -> int32" ) != sw::string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "EVENT _onHpChanged(int32 newHp, string reason)" ) != sw::string::npos, text.c_str() );
}

SW_TEST_FILE_END()
