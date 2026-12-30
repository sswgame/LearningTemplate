/**
 * @file UserSettingsSubsystemTestAccess.h
 * @brief 테스트가 `UserSettingsSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "UserSettingsSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UserSettingsSubsystemTestAccess @brief `UserSettingsSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UserSettingsSubsystemTestAccess
    {
        static constexpr const utf8* kSchemaField              = "_schema";
        static constexpr const utf8* kAppendSchema             = "appendSchema";
        static constexpr const utf8* kFindIndex                = "findIndex";
        static constexpr const utf8* kValueTableField          = "_valueTable";
        static constexpr const utf8* kRegistryField            = "_registry";
        static constexpr const utf8* kInitialize               = "initialize";
        static constexpr const utf8* kShutdown                 = "shutdown";
        static constexpr const utf8* kSetGameDefault           = "setGameDefault";
        static constexpr const utf8* kLoadUserFromDetachedText = "loadUserFromDetachedText";
        static constexpr const utf8* kCaptureScenarioBaseline  = "captureScenarioBaseline";

        static bool loadSchemaFromDetachedText( UserSettingsSubsystem& self, string_view xmlText, string_view sourceName )
        {
            ScopedRollback<UserSettingsSchema> rollback{ test::ReflectedFieldRead::edit<UserSettingsSchema>( self, kSchemaField ) };
            if ( test::ReflectedMethod<bool( bool )>::call( self, kAppendSchema, test::ReflectedFieldRead::edit<UserSettingsSchema>( self, kSchemaField ).loadFromDetachedText( xmlText, sourceName ) ) == false )
                return false;
            rollback.commit();
            return true;
        }

        static string_view getDefaultValue( const UserSettingsSubsystem& self, const hashed_string& settingID )
        {
            const optional<uint32> settingIndex = test::ReflectedMethod<optional<uint32>( const hashed_string& )>::call( self, kFindIndex, settingID );
            return settingIndex.has_value() ? string_view( test::ReflectedFieldRead::readReference<UserSettingsSubsystem::ValueTable>( self, kValueTableField ).getDefault( *settingIndex ) ) : string_view{};
        }
        static UserSettingsHandlerRegistry& getRegistry( UserSettingsSubsystem& self ) { return test::ReflectedFieldRead::edit<UserSettingsHandlerRegistry>( self, kRegistryField ); }
        static void                         initialize( UserSettingsSubsystem& self, const UserSettingsTargets& targets ) { test::ReflectedMethod<void( const UserSettingsTargets& )>::call( self, kInitialize, targets ); }
        static void                         shutdown( UserSettingsSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
        static bool                         setGameDefault( UserSettingsSubsystem& self, const hashed_string& settingID, string_view value ) { return test::ReflectedMethod<bool( const hashed_string&, string_view )>::call( self, kSetGameDefault, settingID, value ); }
        static UserSettingsFileReadResult   loadUserFromDetachedText( UserSettingsSubsystem& self, string_view jsonText, string_view sourceName ) { return test::ReflectedMethod<UserSettingsFileReadResult( string_view, string_view )>::call( self, kLoadUserFromDetachedText, jsonText, sourceName ); }
        static void                         captureScenarioBaseline( UserSettingsSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kCaptureScenarioBaseline ); }
    };
} // namespace sw
