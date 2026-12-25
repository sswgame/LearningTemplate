#include "pch.h"

#include "Core/Delegate/DecoratorChain.h"
#include "Core/Memory/Memory.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDecoratorChain )

namespace
{
    /** @brief 감쌀 인터페이스입니다. */
    class ITestValue
    {
    public:
        virtual ~ITestValue()          = default;
        virtual int32 getValue() const = 0;
    };

    /** @brief 사슬의 맨 안쪽입니다. */
    class BaseTestValue final : public ITestValue
    {
    public:
        int32 getValue() const override { return 1; }
    };

    /** @brief 안쪽 값에 더하는 데코레이터입니다. 살아 있는 수를 센다(빼기가 바로 지우는지 본다). */
    class OffsetTestValue final : public ITestValue
    {
    public:
        static inline int32 s_liveCount = 0;

        OffsetTestValue( ITestValue& inner, int32 offset )
            : _inner{ inner }
            , _offset{ offset }
        {
            ++s_liveCount;
        }
        ~OffsetTestValue() override { --s_liveCount; }
        int32 getValue() const override { return _inner.getValue() + _offset; }

    private:
        ITestValue& _inner;
        int32       _offset;
    };

    sw::DecoratorChain<ITestValue>::FactoryDelegate makeOffset( int32 offset )
    {
        return SW_DELEGATE_LAMBDA( sw::DecoratorChain<ITestValue>::FactoryDelegate, [offset]( ITestValue& inner )
        { return sw::unique_ptr<ITestValue>( sw::make_unique<OffsetTestValue>( inner, offset ) ); } );
    }
} // namespace

// 더한 감싸기는 경계에서만 사슬에 든다 — 프레임 도중 `get` 이 바뀌지 않는다. 먼저 더한 것이 안쪽이다.
SW_TEST_CASE( DecoratorSlotTest, AddsOnlyAtTheFrameBoundary )
{
    BaseTestValue                 base;
    sw::DecoratorChain<ITestValue> slot{ base };
    sw::Subscription              inner = slot.add( makeOffset( 10 ) );
    SW_EXPECT_EQUAL( 1, slot.get().getValue() );
    SW_EXPECT_TRUE( slot.isDirty() );
    SW_EXPECT_TRUE( slot.applyAtFrameBoundary() );
    SW_EXPECT_EQUAL( 11, slot.get().getValue() );
    sw::Subscription outer = slot.add( makeOffset( 100 ) );
    SW_EXPECT_EQUAL( 11, slot.get().getValue() );
    SW_EXPECT_TRUE( slot.applyAtFrameBoundary() );
    SW_EXPECT_EQUAL( 111, slot.get().getValue() );
    SW_EXPECT_FALSE( slot.applyAtFrameBoundary() ); // 바뀐 것이 없으면 다시 짓지 않는다
}

// 구독을 놓으면 사슬을 바로 허문다 — 놓는 DLL 의 객체가 그 DLL 이 내려가기 전에 사라진다. 남은 것은 다음 경계에 다시 든다.
SW_TEST_CASE( DecoratorSlotTest, ReleaseTearsTheChainDownAtOnce )
{
    BaseTestValue base;
    {
        sw::DecoratorChain<ITestValue> slot{ base };
        sw::Subscription              first  = slot.add( makeOffset( 10 ) );
        sw::Subscription              second = slot.add( makeOffset( 100 ) );
        (void)slot.applyAtFrameBoundary();
        SW_EXPECT_EQUAL( 2, OffsetTestValue::s_liveCount );
        first.reset();
        SW_EXPECT_EQUAL( 0, OffsetTestValue::s_liveCount );
        SW_EXPECT_EQUAL( 1, slot.get().getValue() );
        SW_EXPECT_TRUE( slot.applyAtFrameBoundary() );
        SW_EXPECT_EQUAL( 101, slot.get().getValue() );
        SW_EXPECT_EQUAL( size_t{ 1 }, slot.getBuiltCount() );
    }
    SW_EXPECT_EQUAL( 0, OffsetTestValue::s_liveCount ); // 칸이 사라지면 사슬도 사라지고, 남은 구독은 무효가 된다
}

// 바깥에 하나를 더하면 이미 지은 안쪽 층은 그대로다(그 층이 든 상태가 남는다). 가운데를 빼면 그 바깥만 다시 짓는다.
SW_TEST_CASE( DecoratorSlotTest, RebuildKeepsTheUnchangedInnerLayers )
{
    BaseTestValue base;
    {
        sw::DecoratorChain<ITestValue> slot{ base };
        sw::Subscription              first = slot.add( makeOffset( 10 ) );
        (void)slot.applyAtFrameBoundary();
        const ITestValue* const pFirstLayer = &slot.get();

        sw::Subscription second = slot.add( makeOffset( 100 ) );
        sw::Subscription third  = slot.add( makeOffset( 1000 ) );
        SW_EXPECT_TRUE( slot.applyAtFrameBoundary() );
        SW_EXPECT_EQUAL( 1111, slot.get().getValue() );
        SW_EXPECT_EQUAL( 3, OffsetTestValue::s_liveCount );

        second.reset(); // 가운데를 뺀다 — 그 층과 바깥(셋째)만 허문다
        SW_EXPECT_EQUAL( 1, OffsetTestValue::s_liveCount );
        SW_EXPECT_TRUE( &slot.get() == pFirstLayer );
        SW_EXPECT_TRUE( slot.applyAtFrameBoundary() );
        SW_EXPECT_EQUAL( 1011, slot.get().getValue() );
        SW_EXPECT_EQUAL( size_t{ 2 }, slot.getBuiltCount() );
    }
    SW_EXPECT_EQUAL( 0, OffsetTestValue::s_liveCount );
}

SW_TEST_FILE_END()
