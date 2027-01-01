#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOReflectedTestState.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"

#include <limits>
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestStateIOReflected )
using namespace sw;

// StateIOReflectedTest — 리플렉션 상태 칸(`PROPERTY( RuntimeState )`)을 선언에서 싣는다: 모든 상태 칸이 왕복하고 상태가 아닌 칸은 실리지 않으며,
// 판은 타입(`REFLECT( Version )`)에 있고 옛 판은 그 타입의 패치 사슬이 올린다. 칸을 바꾸고 판을 안 올린 바이트는 틀리게 읽지 않고 거절한다(nogpu).

namespace
{
    struct StateIOReflectedTestPatches
    {
        /** @brief 판 0 → 1: 체력을 int16 에서 int32 로 넓히고 새 칸 속도를 데이터 규칙(1.5)으로 채운다. */
        static bool convertHealthAndAddSpeed( Archive& inOldBody, Archive& outNewBody )
        {
            int16 health = 0;
            inOldBody >> health;
            outNewBody << static_cast<int32>( health ) << 1.5f;
            return inOldBody.isOk();
        }
    };

    /** @brief 판 @p version · 배치 해시 @p layoutHash 머리 뒤에 @p body 를 붙인 바이트를 @p inoutState 로 읽습니다. */
    template <typename TState, typename TBody>
    bool readCrafted( uint32 version, uint64 layoutHash, TBody&& body, TState& inoutState )
    {
        Archive crafted;
        crafted << version << layoutHash;
        body( crafted );
        return sw::StateBytesTestUtil::readFrom( crafted, inoutState );
    }

    template <typename T>
    uint64 computeLayoutHash()
    {
        const TypeInfo* pType = TypeLookupCache{}.find( ReflectTypeName::typeFullyQualifiedName<T>() );
        SW_ASSERT( pType != nullptr );
        return StateIOTestAccess::computeReflectedLayoutHash( *pType );
    }
} // namespace

SW_STATIC_REGISTRATION( FormatUpgradeStep, stateIOReflectedTest0To1, FormatUpgradeStep::makeTypePatch<&StateIOReflectedTestPatches::convertHealthAndAddSpeed>( "sw::StateIOReflectedTestVersioned", 0 ) );

/**
 * @brief [StateIOReflectedTest] 상태 칸은 형식마다 모두 왕복하고(구조체 · 구조체 시퀀스 · 비트필드 포함), 상태가 아닌 칸은 실리지 않아 읽는 쪽의 값 그대로다
 */
SW_TEST_CASE( StateIOReflectedTest, EveryStateFieldRoundTripsAndOthersStay )
{
    sw::StateIOReflectedTestState state;
    state._steps        = 7;
    state._target       = sw::float3{ 4.0f, 5.0f, 6.0f };
    state._cell         = sw::int2{ -3, 12 };
    state._note         = "running";
    state._label        = sw::hashed_string( "Gate" );
    state._phase        = sw::StateIOReflectedTestPhase::Done;
    state._part._count  = 3;
    state._part._weight = 2.5f;
    state._listPart.resize( 2 );
    state._listPart[1]._count = 9;
    state._listVisited        = { 1, 4, 9 };
    state._tuning             = 0.9f;
    state._bOpen              = SW_TRUE;

    sw::Archive written;
    state.writeState( written );
    sw::Archive                   reading( written.getData(), written.getSize() );
    sw::StateIOReflectedTestState restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, reading.getRemainingBytes() );
    SW_EXPECT_EQUAL( 7, restored._steps );
    SW_EXPECT_NEAR( 5.0f, restored._target._y, 1.0e-6f );
    SW_EXPECT_EQUAL( -3, restored._cell._x );
    SW_EXPECT_EQUAL( 12, restored._cell._y );
    SW_EXPECT_TRUE( restored._note == "running" );
    SW_EXPECT_TRUE( restored._label == sw::hashed_string( "Gate" ) );
    SW_EXPECT_TRUE( restored._phase == sw::StateIOReflectedTestPhase::Done );
    SW_EXPECT_EQUAL( 3, restored._part._count );
    SW_EXPECT_NEAR( 2.5f, restored._part._weight, 1.0e-6f );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listPart.size() );
    SW_EXPECT_EQUAL( 9, restored._listPart[1]._count );
    SW_REQUIRE_EQUAL( size_t{ 3 }, restored._listVisited.size() );
    SW_EXPECT_EQUAL( 9, restored._listVisited[2] );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bOpen } );
    SW_EXPECT_NEAR( 0.5f, restored._tuning, 1.0e-6f ); // 상태가 아닌 칸은 실리지 않는다
}

/**
 * @brief [StateIOReflectedTest] 판이 같은데 칸 배치 해시가 다른 바이트(칸을 바꾸고 판을 안 올림)는 틀리게 읽지 않고 거절하며 상태는 그대로다
 */
SW_TEST_CASE( StateIOReflectedTest, SameVersionWithAnotherLayoutIsRefused )
{
    sw::StateIOReflectedTestVersioned state;
    state._health    = 11;
    const uint64 now = computeLayoutHash<sw::StateIOReflectedTestVersioned>();
    SW_EXPECT_TRUE( now != computeLayoutHash<sw::StateIOReflectedTestMixed>() );
    SW_EXPECT_EQUAL( now, computeLayoutHash<sw::StateIOReflectedTestVersioned>() ); // 같은 선언이면 같은 해시다

    const auto body = []( sw::Archive& outValue )
    { outValue << int32{ 3 } << 2.0f; };
    SW_EXPECT_LOG( "StateIO.ReflectedLayoutChanged" );
    SW_EXPECT_FALSE( readCrafted( 1, now + 1, body, state ) );
    SW_EXPECT_EQUAL( 11, state._health );
    SW_EXPECT_TRUE( readCrafted( 1, now, body, state ) );
    SW_EXPECT_EQUAL( 3, state._health );
}

/**
 * @brief [StateIOReflectedTest] 첫 판(0) 본문은 그 타입의 패치 사슬(`FormatUpgradeStep::makeTypePatch`)로 올라 읽히고, 새 판(2)은 거절한다 — 판은 그릇이 아니라 타입에 있다
 */
SW_TEST_CASE( StateIOReflectedTest, OldVersionIsPatchedThroughTheTypeChain )
{
    sw::StateIOReflectedTestVersioned state;
    SW_REQUIRE_TRUE( readCrafted( 0, 0, []( sw::Archive& outValue )
    { outValue << int16{ 7 }; }, state ) );
    SW_EXPECT_EQUAL( 7, state._health );
    SW_EXPECT_NEAR( 1.5f, state._speed, 1.0e-6f );

    // 올려 읽은 상태는 지금 판으로 다시 쓴다
    sw::Archive rewritten;
    state.writeState( rewritten );
    sw::Archive                       again( rewritten.getData(), rewritten.getSize() );
    sw::StateIOReflectedTestVersioned reread;
    SW_REQUIRE_TRUE( reread.readState( again ) );
    SW_EXPECT_EQUAL( 7, reread._health );

    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    SW_EXPECT_FALSE( readCrafted( 2, 0, []( sw::Archive& outValue )
    { outValue << int32{ 1 } << 1.0f; }, state ) );
    SW_EXPECT_EQUAL( 7, state._health );
}

/**
 * @brief [StateIOReflectedTest] 열거자 밖 값과 `PROPERTY( Min )` 밖 값은 거절하고 상태는 그대로다(사본에 읽는다)
 */
SW_TEST_CASE( StateIOReflectedTest, OutOfRangeValuesAreRefused )
{
    sw::StateIOReflectedTestState source;
    source._steps = 4;
    sw::Archive written;
    source.writeState( written );

    // 머리(12) 뒤 첫 칸 `_steps` 를 -1 로 바꾼다
    sw::vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    const int32       negative = -1;
    Memory::copy( bytes.data() + sizeof( uint32 ) + sizeof( uint64 ), &negative, sizeof( negative ) );
    sw::Archive                   reading( bytes.data(), bytes.size() );
    sw::StateIOReflectedTestState restored;
    restored._steps = 2;
    SW_EXPECT_FALSE( restored.readState( reading ) ); // 범위 밖은 손 `io.check` 처럼 로그 없이 읽기만 실패한다
    SW_EXPECT_EQUAL( 2, restored._steps );
}

/**
 * @brief [StateIOReflectedTest] 손 본문은 리플렉션 칸 뒤에 리플렉션 밖 값과 칸 사이 검사를 더한다 — 둘 다 왕복하고 검사를 어긴 바이트는 거절한다
 */
SW_TEST_CASE( StateIOReflectedTest, HandBodyAddsValuesOutsideReflection )
{
    sw::StateIOReflectedTestMixed state;
    state._limit    = 20;
    state._handOnly = 15;
    sw::Archive written;
    state.writeState( written );
    sw::Archive                   reading( written.getData(), written.getSize() );
    sw::StateIOReflectedTestMixed restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 20, restored._limit );
    SW_EXPECT_EQUAL( 15, restored._handOnly );

    const uint64 hash = computeLayoutHash<sw::StateIOReflectedTestMixed>();
    // 판을 적지 않은 형식은 첫 판(0)이다 — 지금 판의 바이트라 손 검사까지 간다.
    SW_EXPECT_FALSE( readCrafted( 0, hash, []( sw::Archive& outValue )
    { outValue << int32{ 5 } << int32{ 6 }; }, restored ) ); // 손 값이 한도를 넘는다
    SW_EXPECT_EQUAL( 15, restored._handOnly );
}

/**
 * @brief [StateIOReflectedTest] 내장 표의 State 역할 · Layout 으로 실리는 칸(실수 · 큰 정수 · 쿼터니언 · int2 시퀀스 · 이름 시퀀스)이 FATAL 없이 왕복한다
 */
SW_TEST_CASE( StateIOReflectedTest, BuiltinLayoutPropertiesRoundTrip )
{
    sw::StateIOReflectedTestBuiltins state;
    state._clock    = 12.25;
    state._ticket   = 0x1122334455667788ull;
    state._facing   = sw::quaternion{ 0.0f, 0.6f, 0.0f, 0.8f };
    state._listCell = {
        sw::int2{-1,   2},
        sw::int2{30, -40}
    };
    state._listTag = { sw::hashed_string( "Gate" ), sw::hashed_string( "Lever" ) };

    sw::Archive written;
    state.writeState( written );
    sw::Archive                      reading( written.getData(), written.getSize() );
    sw::StateIOReflectedTestBuiltins restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, reading.getRemainingBytes() );
    SW_EXPECT_EQUAL( 12.25, restored._clock );
    SW_EXPECT_EQUAL( state._ticket, restored._ticket );
    SW_EXPECT_EQUAL( 0.6f, restored._facing._y );
    SW_EXPECT_EQUAL( 0.8f, restored._facing._w );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listCell.size() );
    SW_EXPECT_EQUAL( 30, restored._listCell[1]._x );
    SW_EXPECT_EQUAL( -40, restored._listCell[1]._y );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listTag.size() );
    SW_EXPECT_TRUE( restored._listTag[1] == sw::hashed_string( "Lever" ) );
}

/** @brief 자식 역할: 값 형식(`REFLECT( Value )`)이 든 상태를 쓴다 — 여기서 멈춰야 한다(표식은 멈추지 않았을 때만 찍힌다). */
SW_TEST_CHILD_ROLE( StateIOReflectedTest, ValueTypeStateChild )
{
    sw::StateIOReflectedTestValueType state;
    sw::Archive                    written;
    state.writeState( written );
    SW_EXPECT_TRUE_MSG( false, "a value type without a state codec was written into state bytes" );
}

/**
 * @brief [StateIOReflectedTest] 값 형식(`REFLECT( Value )`) 칸은 상태 바이트에 실리지 않고 멈춘다 — 오브젝트 핸들이 이 갈래이고, 세이브에 실린 런타임 id 는 다른 실행에서 남의 오브젝트를 가리킨다
 */
SW_TEST_CASE( StateIOReflectedTest, ValueTypesAreRefused, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "StateIOReflectedTest.ValueTypeStateChild", {}, sw::Duration::fromSeconds( 120 ) );
    SW_REQUIRE_TRUE_MSG( child._exitCode.has_value(), child.getOutputTail() );
    SW_EXPECT_FALSE_MSG( *child._exitCode == 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "StateIOReflectedTestValueType::_target" ), child.getOutputTail() );
}

/**
 * @brief [StateIOReflectedTest] int2 칸은 성분마다(int32 둘) 실려 손 함수 `StateIO::writeInt2` 와 같은 바이트다 — 이름 표에서 Layout 으로 옮겨도 옛 바이트를 그대로 읽는다
 */
SW_TEST_CASE( StateIOReflectedTest, Int2BytesMatchTheHandWriter )
{
    sw::StateIOReflectedTestCell state;
    state._cell = sw::int2{ -7, 123456 };
    sw::Archive written;
    state.writeState( written );

    sw::Archive expected;
    StateIOTestAccess::writeInt2( expected, state._cell );
    // 머리(판 · 배치 해시) 뒤의 본문이 손 함수의 바이트와 같다.
    SW_REQUIRE_TRUE( written.getSize() == sizeof( uint32 ) + sizeof( uint64 ) + expected.getSize() );
    const uint8* pBody = static_cast<const uint8*>( written.getData() ) + written.getSize() - expected.getSize();
    SW_EXPECT_TRUE( Memory::compare( expected.getData(), pBody, expected.getSize() ) == 0 );
}

/**
 * @brief [StateIOReflectedTest] 잇닿은 비트필드 깃발은 8 개까지 한 바이트에 낮은 비트부터 묶이고, 다른 칸이 끼면 묶음이 끊긴다. 칸 없는 높은 비트가 선 바이트는 거절한다
 */
SW_TEST_CASE( StateIOReflectedTest, BitFieldFlagsArePackedIntoBytes )
{
    sw::StateIOReflectedTestFlags state;
    state._bA      = SW_TRUE;
    state._bH      = SW_TRUE;
    state._bI      = SW_TRUE;
    state._between = 42;
    state._bJ      = SW_TRUE;
    sw::Archive written;
    state.writeState( written );
    // 머리 + 깃발 8 개 한 바이트 + 깃발 하나 한 바이트 + int32 + 깃발 하나 한 바이트
    SW_REQUIRE_EQUAL( size_t{ sw::StateIO::kReflectedHeaderBytes + 1 + 1 + sizeof( int32 ) + 1 }, size_t{ written.getSize() } );
    const uint8* pBody = static_cast<const uint8*>( written.getData() ) + sw::StateIO::kReflectedHeaderBytes;
    SW_EXPECT_EQUAL( uint32{ 0x81 }, uint32{ pBody[0] } );
    SW_EXPECT_EQUAL( uint32{ 0x01 }, uint32{ pBody[1] } );

    sw::Archive                   reading( written.getData(), written.getSize() );
    sw::StateIOReflectedTestFlags restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bA } );
    SW_EXPECT_EQUAL( uint32{ SW_FALSE }, uint32{ restored._bB } );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bH } );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bI } );
    SW_EXPECT_EQUAL( 42, restored._between );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bJ } );

    // 깃발 하나짜리 묶음(_bI)의 둘째 비트를 세운 바이트는 다른 배치다 — 읽지 않고 상태는 그대로다
    sw::vector<uint8> bytes( static_cast<const uint8*>( written.getData() ), static_cast<const uint8*>( written.getData() ) + written.getSize() );
    bytes[sw::StateIO::kReflectedHeaderBytes + 1] = 0x03;
    sw::Archive                   tampered( bytes.data(), bytes.size() );
    sw::StateIOReflectedTestFlags untouched;
    SW_EXPECT_FALSE( untouched.readState( tampered ) );
    SW_EXPECT_EQUAL( uint32{ SW_FALSE }, uint32{ untouched._bI } );
}

/**
 * @brief [StateIOReflectedTest] 값 형식이 낸 상태 코덱(Core `value` 오버로드 · 위층 `serializeState`)으로 칸이 실린다 — 바이트는 손 함수와 같고, 코덱의 읽기 검사(NaN · 씨앗 0 · 형식 규칙)가 그대로 거절한다
 */
SW_TEST_CASE( StateIOReflectedTest, ValueTypesCarryTheirOwnStateCodec )
{
    sw::StateIOReflectedTestValues state;
    state._cooldown = sw::Countdown{ sw::Duration::fromMilliseconds( -250 ) };
    state._arrival.add( 0.5f );
    state._random.setSeed( 77u );
    state._ticket._value = 8;
    state._listCooldown  = { sw::Countdown{ sw::Duration::fromSeconds( 1 ) }, sw::Countdown{ sw::Duration::fromSeconds( 2 ) } };
    sw::Archive written;
    state.writeState( written );

    // 머리 뒤 본문은 손 함수가 쓰는 바이트와 같다
    sw::Archive expected;
    StateIOTestAccess::writeCountdown( expected, state._cooldown );
    StateIOTestAccess::writeRateAccumulator( expected, state._arrival );
    StateIOTestAccess::writeRandom( expected, state._random );
    expected << uint32{ 8 } << uint32{ 2 };
    StateIOTestAccess::writeCountdown( expected, state._listCooldown[0] );
    StateIOTestAccess::writeCountdown( expected, state._listCooldown[1] );
    SW_REQUIRE_EQUAL( size_t{ sw::StateIO::kReflectedHeaderBytes + expected.getSize() }, size_t{ written.getSize() } );
    const uint8* pBody = static_cast<const uint8*>( written.getData() ) + sw::StateIO::kReflectedHeaderBytes;
    SW_EXPECT_TRUE( Memory::compare( expected.getData(), pBody, expected.getSize() ) == 0 );

    sw::Archive                    reading( written.getData(), written.getSize() );
    sw::StateIOReflectedTestValues restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( -0.25f, restored._cooldown._remaining );
    SW_EXPECT_EQUAL( 0.5f, restored._arrival._fraction );
    SW_EXPECT_EQUAL( state._random.getState(), restored._random.getState() );
    SW_EXPECT_EQUAL( uint32{ 8 }, restored._ticket._value );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listCooldown.size() );
    SW_EXPECT_EQUAL( 2.0f, restored._listCooldown[1]._remaining );

    const uint64 hash        = computeLayoutHash<sw::StateIOReflectedTestValues>();
    const auto   craftValues = [&]( float32 remaining, uint32 randomState, uint32 ticket )
    {
        return [=]( sw::Archive& outValue )
        { outValue << remaining << 0.5f << randomState << ticket << uint32{ 0 }; };
    };
    // 음성 대조: 같은 꼴의 바른 바이트는 읽힌다
    sw::StateIOReflectedTestValues target;
    SW_EXPECT_TRUE( readCrafted( 0, hash, craftValues( 1.0f, 5u, 4u ), target ) );
    SW_EXPECT_FALSE( readCrafted( 0, hash, craftValues( std::numeric_limits<float32>::quiet_NaN(), 5u, 4u ), target ) ); // Countdown 은 NaN 을 거절한다
    SW_EXPECT_FALSE( readCrafted( 0, hash, craftValues( 1.0f, 0u, 4u ), target ) );                                      // 난수 상태 0 은 거절한다
    SW_EXPECT_FALSE( readCrafted( 0, hash, craftValues( 1.0f, 5u, 3u ), target ) );                                      // 위층 형식의 규칙(짝수)도 그대로다
    SW_EXPECT_EQUAL( 1.0f, target._cooldown._remaining );                                                                    // 거절한 읽기는 상태를 바꾸지 않는다
}

/**
 * @brief [StateIOReflectedTest] Snapshot 직렬화(바이너리 · JSON)도 값 형식 칸을 상태 바이트와 같은 코덱으로 싣는다 — 왕복하고, 코덱이 거절하는 값(NaN 남은 시간)은 읽기가 실패한다
 */
SW_TEST_CASE( StateIOReflectedTest, SnapshotSerializersUseTheStateValueCodec )
{
    const sw::SerializeContext& context = sw::SerializeContext::getDefault( sw::SerializePurpose::Snapshot );
    const sw::TypeInfo*         pType   = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestValues>() );
    SW_REQUIRE_TRUE( pType != nullptr );

    sw::StateIOReflectedTestValues state;
    state._cooldown = sw::Countdown{ sw::Duration::fromMilliseconds( 1250 ) };
    state._random.setSeed( 91u );
    state._ticket._value = 6;
    state._listCooldown  = { sw::Countdown{ sw::Duration::fromSeconds( 3 ) } };

    // 칸 글 경로(`formatPropertyText` · `applyPropertyText`)도 값 코덱을 탄다 — 묶음을 넘기지 않으면 "null" 이 나갔다
    const sw::PropertyInfo* pCooldown = pType->findProperty( sw::hashed_string( "_cooldown" ) );
    SW_REQUIRE_TRUE( pCooldown != nullptr );
    const sw::string               cooldownText = sw::PropertySerializer::formatPropertyText( *pCooldown, sw::ObjectAddress{ &state }, context );
    sw::StateIOReflectedTestValues byText;
    SW_EXPECT_TRUE( sw::PropertySerializer::applyPropertyText( *pCooldown, sw::MutableObjectAddress{ &byText }, cooldownText, context ) );
    SW_EXPECT_EQUAL( state._cooldown._remaining, byText._cooldown._remaining );

    // 바이너리 벡터 칸도 성분이 유한하지 않으면 거절한다
    const sw::float3 notFinite{ 1.0f, std::numeric_limits<float32>::quiet_NaN(), 0.0f };
    sw::float3       readBack{};
    size_t           offset = 0;
    SW_EXPECT_TRUE( sw::ValueSerializer::deserializeValueBinary( sw::MutableValueAddress{ &readBack }, sw::hashed_string( "float3" ), reinterpret_cast<const uint8*>( &notFinite ),
                                                                 sizeof( notFinite ), offset, context ) == sw::FieldReadResult::FieldFailed );

    sw::vector<uint8> bytes;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &state, *pType, bytes, {}, context ) );
    sw::StateIOReflectedTestValues fromBinary;
    SW_REQUIRE_TRUE( sw::BinarySerializer::deserialize( &fromBinary, *pType, bytes.data(), bytes.size(), {}, context ).isRead() );
    SW_EXPECT_EQUAL( 1.25f, fromBinary._cooldown._remaining );
    SW_EXPECT_EQUAL( state._random.getState(), fromBinary._random.getState() );
    SW_EXPECT_EQUAL( uint32{ 6 }, fromBinary._ticket._value );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fromBinary._listCooldown.size() );
    SW_EXPECT_EQUAL( 3.0f, fromBinary._listCooldown[0]._remaining );

    const sw::string               json = sw::JSONSerializer::writeNestedText( &state, *pType, context );
    sw::StateIOReflectedTestValues fromText;
    SW_REQUIRE_TRUE_MSG( sw::JSONSerializer::deserialize( &fromText, *pType, json, {}, context ).isRead(), json.c_str() );
    SW_EXPECT_EQUAL( 1.25f, fromText._cooldown._remaining );
    SW_EXPECT_EQUAL( uint32{ 6 }, fromText._ticket._value );

    // 상태 바이트 코덱의 거절이 Snapshot 에도 걸린다(따로 둔 규칙이 없다). 홀수 표는 위층 형식의 규칙이다.
    sw::StateIOReflectedTestValues odd = state;
    odd._ticket._value                 = 7;
    sw::vector<uint8> oddBytes;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &odd, *pType, oddBytes, {}, context ) );
    sw::StateIOReflectedTestValues target;
    SW_EXPECT_FALSE( sw::BinarySerializer::deserialize( &target, *pType, oddBytes.data(), oddBytes.size(), {}, context ).isRead() );
}

/**
 * @brief [StateIOReflectedTest] 상태 코덱만 가진 값 형식의 저장 바이트는 `[크기 u32][코덱 바이트]`, 저장 글은 코덱 바이트의 소문자 16 진 그대로다 — 갈래 판정을 옮겨도 이미 쓴 스냅샷이 읽힌다
 */
SW_TEST_CASE( StateIOReflectedTest, SnapshotValueCodecBytesArePinned )
{
    const sw::SerializeContext& context = sw::SerializeContext::getDefault( sw::SerializePurpose::Snapshot );
    const sw::TypeInfo*         pType   = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestValues>() );
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pCooldown = pType->findProperty( sw::hashed_string( "_cooldown" ) );
    const sw::PropertyInfo* pTicket   = pType->findProperty( sw::hashed_string( "_ticket" ) );
    const sw::PropertyInfo* pList     = pType->findProperty( sw::hashed_string( "_listCooldown" ) );
    SW_REQUIRE_TRUE( pCooldown != nullptr && pTicket != nullptr && pList != nullptr );
    SW_EXPECT_TRUE( pCooldown->resolveValueTypes( context.getTypeRegistry() ).classify() == sw::ReflectValueType::StateCodec );
    SW_EXPECT_TRUE( pList->resolveElementTypes( context.getTypeRegistry() ).classify() == sw::ReflectValueType::StateCodec );
    SW_EXPECT_TRUE( pList->findStateValue() != nullptr && pList->findStateValue() == pCooldown->findStateValue() );

    const sw::Countdown                  cooldown{ sw::Duration::fromMilliseconds( 1250 ) };
    const sw::StateIOReflectedTestTicket ticket{ 8 };
    const sw::vector<uint8>              expectedCooldown{ 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x3F };
    const sw::vector<uint8>              expectedTicket{ 0x04, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00 };
    sw::vector<uint8>                    cooldownBytes;
    sw::vector<uint8>                    ticketBytes;
    SW_REQUIRE_TRUE( sw::ValueSerializer::serializeValueBinary( sw::ValueAddress{ &cooldown }, pCooldown->_typeName, cooldownBytes, context, pCooldown->findValueBinding() ) );
    SW_REQUIRE_TRUE( sw::ValueSerializer::serializeValueBinary( sw::ValueAddress{ &ticket }, pTicket->_typeName, ticketBytes, context, pTicket->findValueBinding() ) );
    SW_EXPECT_TRUE( cooldownBytes == expectedCooldown );
    SW_EXPECT_TRUE( ticketBytes == expectedTicket );
    SW_EXPECT_EQUAL( sw::string( "0000a03f" ), sw::ValueSerializer::formatValueText( sw::ValueAddress{ &cooldown }, pCooldown->_typeName, context, pCooldown->findValueBinding() ) );
    SW_EXPECT_EQUAL( sw::string( "08000000" ), sw::ValueSerializer::formatValueText( sw::ValueAddress{ &ticket }, pTicket->_typeName, context, pTicket->findValueBinding() ) );
}

/**
 * @brief [StateIOReflectedTest] 상태 코덱만 가진 값도 글로 실을 수 있다고 답하고, 그 답을 보는 글 인자 쓰기가 칸을 빠뜨리지 않아 왕복한다 — 결함이면 읽고 쓸 수 있는 칸을 실을 수 없다고 답해 말없이 사라진다
 */
SW_TEST_CASE( StateIOReflectedTest, StateCodecValuesAreCarriedAsText )
{
    const sw::SerializeContext& context   = sw::SerializeContext::getDefault( sw::SerializePurpose::Authoring );
    const sw::TypeInfo*         pType     = sw::StateIOReflectedTestValues::StaticType();
    const sw::PropertyInfo&     cooldown  = pType->requireCodeProperty( sw::hashed_string( "_cooldown" ) );
    const sw::PropertyInfo&     listProp  = pType->requireCodeProperty( sw::hashed_string( "_listCooldown" ) );
    SW_EXPECT_TRUE( sw::ValueSerializer::canCarryValueType( cooldown._typeName, cooldown.findValueBinding(), context ) );
    SW_EXPECT_FALSE( sw::ValueSerializer::canCarryValueType( cooldown._typeName, nullptr, context ) ); // 코덱은 묶음에만 있다
    SW_EXPECT_TRUE( sw::PropertySerializer::canCarryProperty( cooldown, context ) );
    SW_EXPECT_TRUE( sw::PropertySerializer::canCarryProperty( listProp, context ) );
    SW_EXPECT_TRUE( sw::PropertySerializer::findTextList( listProp, context ) != nullptr );

    sw::StateIOReflectedTestValues       state;
    const sw::StateIOReflectedTestValues defaults{};
    state._cooldown     = sw::Countdown{ sw::Duration::fromMilliseconds( 1250 ) };
    state._listCooldown = { sw::Countdown{ sw::Duration::fromMilliseconds( 500 ) }, sw::Countdown{ sw::Duration::fromMilliseconds( 3000 ) } };
    const sw::string               text = sw::InstancedStructText::write( &state, &defaults, *pType );
    sw::StateIOReflectedTestValues restored;
    SW_REQUIRE_TRUE_MSG( sw::InstancedStructText::read( &restored, *pType, sw::InstancedStructText::splitList( text, ',' ) ).has_value(), text.c_str() );
    SW_EXPECT_EQUAL( 1.25f, restored._cooldown._remaining );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listCooldown.size() );
    SW_EXPECT_EQUAL( 0.5f, restored._listCooldown[0]._remaining );
    SW_EXPECT_EQUAL( 3.0f, restored._listCooldown[1]._remaining );
}

/**
 * @brief [StateIOReflectedTest] 갈래마다(내장 · 열거 · 구조체 · 그 시퀀스) 상태 바이트 본문이 손으로 쓴 바이트와 같다 — 왕복만 보면 쓰기와 읽기가 함께 바뀐 것을 못 잡는다
 */
SW_TEST_CASE( StateIOReflectedTest, EveryValueTypeBodyIsPinned )
{
    sw::StateIOReflectedTestState state;
    state._steps        = 7;
    state._target       = sw::float3{ 4.0f, 5.0f, 6.0f };
    state._cell         = sw::int2{ -3, 12 };
    state._note         = "running";
    state._label        = sw::hashed_string( "Gate" );
    state._phase        = sw::StateIOReflectedTestPhase::Done;
    state._part._count  = 3;
    state._part._weight = 2.5f;
    state._listPart.resize( 1 );
    state._listPart[0]._count = 9;
    state._listVisited        = { 1, 4 };
    state._bOpen              = SW_TRUE;
    sw::Archive written;
    state.writeState( written );

    sw::Archive expected;
    expected << int32{ 7 } << 4.0f << 5.0f << 6.0f << int32{ -3 } << int32{ 12 };
    expected << sw::string_view( "running" ) << sw::string_view( "Gate" );
    expected << int64{ 2 };                              // 열거는 폭과 상관없이 int64
    expected << int32{ 3 } << 2.5f;                      // 구조체는 머리 없이 안쪽 칸
    expected << uint32{ 1 } << int32{ 9 } << 1.0f;       // 구조체 시퀀스
    expected << uint32{ 2 } << int32{ 1 } << int32{ 4 }; // 값 시퀀스
    expected << uint8{ 1 };                              // 비트필드 묶음
    SW_REQUIRE_EQUAL( size_t{ sw::StateIO::kReflectedHeaderBytes + expected.getSize() }, size_t{ written.getSize() } );
    const uint8* pBody = static_cast<const uint8*>( written.getData() ) + sw::StateIO::kReflectedHeaderBytes;
    SW_EXPECT_TRUE( Memory::compare( expected.getData(), pBody, expected.getSize() ) == 0 );
}

/**
 * @brief [StateIOReflectedTest] 칸을 안쪽 구조체로 모아 펼쳐도(`PROPERTY( Flatten )`) 상태 바이트 · 배치 해시 · 저작 글이 바로 선언했을 때와 같고, 서로의 바이트를 읽는다
 */
SW_TEST_CASE( StateIOReflectedTest, FlattenedStructKeepsTheBytes )
{
    const sw::TypeInfo* pFlatType      = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestFlat>() );
    const sw::TypeInfo* pFlattenedType = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestFlattened>() );
    SW_REQUIRE_NOT_NULL( pFlatType );
    SW_REQUIRE_NOT_NULL( pFlattenedType );
    SW_REQUIRE_EQUAL( pFlatType->_listProperty.size(), pFlattenedType->_listProperty.size() );
    for ( size_t index = 0; index < pFlatType->_listProperty.size(); ++index )
    {
        SW_EXPECT_EQUAL( pFlatType->_listProperty[index]._name, pFlattenedType->_listProperty[index]._name );
    }
    SW_EXPECT_EQUAL( computeLayoutHash<sw::StateIOReflectedTestFlat>(), computeLayoutHash<sw::StateIOReflectedTestFlattened>() );

    sw::StateIOReflectedTestFlat flat;
    flat._steps         = 7;
    flat._elapsed       = 0.25f;
    flat._listMark      = { 3, 5 };
    flat._reach         = 2.5f;
    flat._hitCount      = 11;
    flat._swingHitCount = 4;
    flat._bActive       = SW_TRUE;
    flat._bOut          = SW_TRUE;
    sw::StateIOReflectedTestFlattened flattened;
    flattened._steps                = 7;
    flattened._swing._elapsed       = 0.25f;
    flattened._swing._listMark      = { 3, 5 };
    flattened._swing._reach         = 2.5f;
    flattened._hitCount             = 11;
    flattened._swing._swingHitCount = 4;
    flattened._swing._bActive       = SW_TRUE;
    flattened._bOut                 = SW_TRUE;

    sw::Archive flatBytes;
    flat.writeState( flatBytes );
    sw::Archive flattenedBytes;
    flattened.writeState( flattenedBytes );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isSame( flatBytes, flattenedBytes ) );

    sw::StateIOReflectedTestFlattened restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::readFrom( flatBytes, restored ) );
    SW_EXPECT_EQUAL( 0.25f, restored._swing._elapsed );
    SW_EXPECT_TRUE( restored._swing._listMark == flat._listMark );
    SW_EXPECT_EQUAL( 4u, restored._swing._swingHitCount );
    SW_EXPECT_EQUAL( uint32{ SW_FALSE }, uint32{ restored._bOpen } );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._swing._bActive } );
    SW_EXPECT_EQUAL( uint32{ SW_TRUE }, uint32{ restored._bOut } );

    const sw::SerializeContext& snapshot = sw::SerializeContext::getDefault( sw::SerializePurpose::Snapshot );
    SW_EXPECT_EQUAL( sw::JSONSerializer::writeNestedText( &flat, *pFlatType, snapshot ), sw::JSONSerializer::writeNestedText( &flattened, *pFlattenedType, snapshot ) );
}

// 생성 코드가 칸마다 묶는 코덱 판정(`StateIO::findStateValue`) — 값 형식과 그 시퀀스는 코덱이 있고, 반사 구조체 · 열거 · 수는 표와 칸 목록이 싣는다.
static_assert( sw::StateIO::findStateValue<sw::Countdown>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::vector<sw::Countdown>>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::Countdown[2]>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::StateIOReflectedTestTicket>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::StateIOReflectedTestPart>() == nullptr );
static_assert( sw::StateIO::findStateValue<sw::StateIOReflectedTestState>() == nullptr ); // serializeState 가 있어도 반사 형식이다
static_assert( sw::StateIO::findStateValue<sw::StateIOReflectedTestPhase>() == nullptr );
static_assert( sw::StateIO::findStateValue<int32>() == nullptr );

/**
 * @brief [StateIOReflectedTest] 상태 바이트로 오는 모든 등록 형식의 상태 칸(`PROPERTY( RuntimeState )`, 안쪽 구조체 칸 포함)을 `reflected` 가 싣는다
 * @details 코덱 없는 값 형식(Core 템플릿 같은)을 상태 칸에 두면 저장하는 순간 프로세스가 멈춘다. 어느 칸이 실려야 하는지는 런타임 레지스트리
 *          (내장 표 · 열거 · 반사 구조체)가 정해 생성 코드의 static_assert 로 옮길 수 없어서, 여기서 모든 형식을 걸어 걸린 칸을 모두 찍고 진다.
 *          상태 바이트로 오는 형식은 컴포넌트가 아닌 형식과 `Component::kStateBytesRoot` 를 켠 컴포넌트다(그 밖의 컴포넌트는 컴파일이 막는다).
 *          나머지 컴포넌트를 건너뛰는 까닭은 `StateIO::validateStateLayout` 설명에 있다.
 */
SW_TEST_CASE( StateIOReflectedTest, EveryRuntimeStateFieldIsCarried )
{
    const sw::TypeRegistry& registry   = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pComponent = registry.findType( sw::hashed_string( "sw::Component" ) );
    SW_REQUIRE_NOT_NULL( pComponent );
    SW_EXPECT_TRUE( pComponent->hasFlag( TypeDescFlag::StateBytesRoot ) == false );                  // 표시는 기반이 켜야 한다 — 컴포넌트의 기본은 오브젝트 상태다
    const sw::hashed_string refusedFixture = sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestValueType>(); // 멈추는지 보는 픽스처(ValueTypesAreRefused)
    sw::ValidationContext   context;
    registry.forEachType( [&]( const sw::TypeInfo& type )
    {
        const bool bStateBytes = type.isDerivedFrom( pComponent ) == false || type.hasFlag( TypeDescFlag::StateBytesRoot );
        if ( bStateBytes && type._fullyQualifiedName != refusedFixture )
            StateIOTestAccess::validateStateLayout( type, context );
    } );
    for ( const sw::ValidationIssue& issue : context.getIssues() )
    {
        SW_EXPECT_TRUE_MSG( false, issue._message.c_str() );
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, context.getIssues().size() );

    // 걷기가 실을 수 없는 칸을 멈추지 않고 적는지는 멈추는 픽스처로 본다(값 형식 칸 하나).
    const sw::TypeInfo* pRefused = registry.findType( refusedFixture );
    SW_REQUIRE_NOT_NULL( pRefused );
    sw::ValidationContext refused;
    StateIOTestAccess::validateStateLayout( *pRefused, refused );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( refused, "StateIO.UnsupportedStateField" ) );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( refused.joinMessages(), "StateIOReflectedTestValueType::_target" ), refused.joinMessages().c_str() );
}

/**
 * @brief [StateIOReflectedTest] 출시 대조의 배치 글(`describeReflectedLayout`)은 배치 해시의 정규 글이다: 시퀀스 표지 · 안쪽 구조체를 담고 상태가 아닌 칸은 빠지며,
 *        실을 수 없는 칸은 형식 이름을 남기고 오류로 적힌다
 */
SW_TEST_CASE( StateIOReflectedTest, LayoutTextIsTheHashedCanonicalText )
{
    const sw::TypeInfo* pState = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestState>() );
    SW_REQUIRE_NOT_NULL( pState );
    sw::ValidationContext context;
    const sw::string      layout = sw::StateIO::describeReflectedLayout( *pState, true, context );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( layout, "_listPart:[" ), layout.c_str() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( layout, "{" ), layout.c_str() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( layout, "_tuning" ) == false, layout.c_str() );
    SW_EXPECT_EQUAL( 0u, ValidationContextTestAccess::countWithLogID( context, "StateIO.UnsupportedStateField" ) );

    const sw::TypeInfo* pValueType = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::StateIOReflectedTestValueType>() );
    SW_REQUIRE_NOT_NULL( pValueType );
    sw::ValidationContext refused;
    const sw::string      refusedLayout = sw::StateIO::describeReflectedLayout( *pValueType, true, refused );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( refusedLayout, "_target:" ) && refusedLayout.size() > sw::string_view( "_target:;" ).size(), refusedLayout.c_str() );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( refused, "StateIO.UnsupportedStateField" ) );
}

SW_TEST_FILE_END()
