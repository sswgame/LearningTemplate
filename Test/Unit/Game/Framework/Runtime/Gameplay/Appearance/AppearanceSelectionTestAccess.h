/**
 * @file AppearanceSelectionTestAccess.h
 * @brief 테스트가 `AppearanceSelection` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

#if defined( SW_SHIPPING )
    #error "AppearanceSelectionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AppearanceSelectionTestAccess @brief `AppearanceSelection` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppearanceSelectionTestAccess
    {
        static bool isPartial( const AppearanceSelection& self ) { return self.isPartial(); }
        static void writeSelection( BitWriter& writer, const AppearanceSelection& selection, const AppearanceDatabase& database ) { AppearanceSelection::writeSelection( writer, selection, database ); }
        static bool readSelection( BitReader& reader, const AppearanceDatabase& database, AppearanceSelection& outSelection ) { return AppearanceSelection::readSelection( reader, database, outSelection ); }
    };
} // namespace sw
