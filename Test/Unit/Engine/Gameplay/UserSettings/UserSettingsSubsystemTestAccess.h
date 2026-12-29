/**
 * @file UserSettingsSubsystemTestAccess.h
 * @brief 테스트가 `UserSettingsSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#if defined( SW_SHIPPING )
    #error "UserSettingsSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UserSettingsSubsystemTestAccess @brief `UserSettingsSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UserSettingsSubsystemTestAccess
    {
        static bool loadSchemaFromDetachedText( UserSettingsSubsystem& self, string_view xmlText, string_view sourceName )
        {
            ScopedRollback<UserSettingsSchema> rollback{ self._schema };
            if ( self.appendSchema( self._schema.loadFromDetachedText( xmlText, sourceName ) ) == false )
                return false;
            rollback.commit();
            return true;
        }

        static string_view getDefaultValue( const UserSettingsSubsystem& self, const hashed_string& settingID )
        {
            const optional<uint32> settingIndex = self.findIndex( settingID );
            return settingIndex.has_value() ? string_view( self._listState[*settingIndex]._defaultValue ) : string_view{};
        }
        static UserSettingsHandlerRegistry& getRegistry( UserSettingsSubsystem& self ) { return self._registry; }
        static void                         initialize( UserSettingsSubsystem& self, const UserSettingsTargets& targets ) { self.initialize( targets ); }
        static void                         shutdown( UserSettingsSubsystem& self ) { self.shutdown(); }
        static bool                         setGameDefault( UserSettingsSubsystem& self, const hashed_string& settingID, string_view value ) { return self.setGameDefault( settingID, value ); }
        static UserSettingsFileReadResult   loadUserFromDetachedText( UserSettingsSubsystem& self, string_view jsonText, string_view sourceName ) { return self.loadUserFromDetachedText( jsonText, sourceName ); }
        static void                         captureScenarioBaseline( UserSettingsSubsystem& self ) { self.captureScenarioBaseline(); }
    };
} // namespace sw
