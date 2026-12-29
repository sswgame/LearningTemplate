/**
 * @file AppearanceEditModelTestAccess.h
 * @brief 테스트가 `AppearanceEditModel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AppearanceEditModelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct AppearanceEditModelTestAccess @brief `AppearanceEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppearanceEditModelTestAccess
    {
        static constexpr const utf8* kSetSelection = "setSelection";
        static constexpr const utf8* kIsSymmetryPartner = "isSymmetryPartner";

        static void setSelection( AppearanceEditModel& self, const AppearanceSelection& selection ) { test::ReflectedMethod<void( const AppearanceSelection& )>::call( self, kSetSelection, selection ); }
        static bool isSymmetryPartner( const CustomizationParamDef& param, const CustomizationParamDef& other ) { return test::ReflectedMethod<bool( const CustomizationParamDef&, const CustomizationParamDef& )>::callStatic<AppearanceEditModel>( kIsSymmetryPartner, param, other ); }
    };
} // namespace sw::editor
