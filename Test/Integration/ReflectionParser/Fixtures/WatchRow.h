// EXPECT-GEN: self->getStock(
// EXPECT-GEN: self->findStockOf(
// EXPECT-GEN: self->getWrittenCount(
// EXPECT-GEN: self->previewLine(
// EXPECT-GEN: self->getOnlyWatched(
// EXPECT-NOT-SHIPPING: getStock
// EXPECT-NOT-SHIPPING: findStockOf
// EXPECT-NOT-SHIPPING: "shelf"
// EXPECT-NOT-SHIPPING: getWrittenCount
// EXPECT-NOT-SHIPPING: previewLine
// EXPECT-NOT-SHIPPING: getOnlyWatched
// EXPECT-SHIPPING: self->replayCount()
// EXPECT-SHIPPING: self->refill()
// EXPECT-SHIPPING: DescProvider<sw::fixture::WatchOnlySubsystem>
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 감시 값(`Watch` · `WallWatch`)과 에디터 미리보기(`EditorPreview`)는 개발 도구만 부르므로 메서드 줄이 개발 구성에만 든다.
    // 배포가 이름으로 부르는 표지(`Command`)를 함께 적었거나 인스펙터 버튼(`CallInEditor`)일 뿐이면 배포에 남는다.
    REFLECT()
    class WatchRowSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY();
        SW_SUBSYSTEM_NAME( "WatchRowSubsystem", MemoryTag::Game );

        FUNCTION( Watch = "Fixture.Stock", Tooltip = "items in stock" )
        int32 getStock() const { return _stock; }

        FUNCTION( Watch = "Fixture.StockOf", Tooltip = "items on the shelf" )
        int32 findStockOf( int32 shelf ) const { return _stock + shelf; }

        FUNCTION( WallWatch = "Fixture.Written", Tooltip = "files written" )
        int32 getWrittenCount() const { return _stock; }

        FUNCTION( EditorPreview = "FixtureLine" )
        void previewLine( int32 line ) { _stock = line; }

        FUNCTION( Command, Watch = "Fixture.Replayed", Tooltip = "replayed buys" )
        int32 replayCount() { return --_stock; }

        FUNCTION( CallInEditor )
        void refill() { _stock = 0; }

    private:
        PROPERTY( NoSave, ReadOnly )
        int32 _stock{ 0 };
    };

    // 감시 값만 든 형식은 메서드 표 전체가 개발 구성에만 든다.
    REFLECT()
    class WatchOnlySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY();
        SW_SUBSYSTEM_NAME( "WatchOnlySubsystem", MemoryTag::Game );

        FUNCTION( Watch = "Fixture.Only", Tooltip = "always one" )
        int32 getOnlyWatched() const { return 1; }
    };
} // namespace sw::fixture
