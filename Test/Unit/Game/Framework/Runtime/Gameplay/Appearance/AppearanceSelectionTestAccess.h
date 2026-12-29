/**
 * @file AppearanceSelectionTestAccess.h
 * @brief 테스트가 `AppearanceSelection` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AppearanceSelectionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AppearanceSelectionTestAccess @brief `AppearanceSelection` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppearanceSelectionTestAccess
    {
        static constexpr const utf8* kIsPartial = "isPartial";
        static constexpr const utf8* kWriteSelection = "writeSelection";
        static constexpr const utf8* kReadSelection = "readSelection";

        static bool isPartial( const AppearanceSelection& self ) { return test::ReflectedMethod<bool()>::call( self, kIsPartial ); }
        static void writeSelection( BitWriter& writer, const AppearanceSelection& selection, const AppearanceDatabase& database ) { test::ReflectedMethod<void( BitWriter&, const AppearanceSelection&, const AppearanceDatabase& )>::callStatic<AppearanceSelection>( kWriteSelection, writer, selection, database ); }
        static bool readSelection( BitReader& reader, const AppearanceDatabase& database, AppearanceSelection& outSelection ) { return test::ReflectedMethod<bool( BitReader&, const AppearanceDatabase&, AppearanceSelection& )>::callStatic<AppearanceSelection>( kReadSelection, reader, database, outSelection ); }
    };
} // namespace sw
