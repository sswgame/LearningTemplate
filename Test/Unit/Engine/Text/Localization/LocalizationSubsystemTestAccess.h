/**
 * @file LocalizationSubsystemTestAccess.h
 * @brief 테스트가 `LocalizationSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "LocalizationSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LocalizationSubsystemTestAccess @brief `LocalizationSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LocalizationSubsystemTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kListLookupCultureField = "_listLookupCulture";
        static constexpr const utf8* kSetFallbackLanguage = "setFallbackLanguage";
        static constexpr const utf8* kGetFallbackLanguage = "getFallbackLanguage";
        static constexpr const utf8* kSetStartupLanguage = "setStartupLanguage";
        static constexpr const utf8* kFindString = "findString";
        static constexpr const utf8* kClearMissingKeys = "clearMissingKeys";

        static vector<string> getLookupChain( const LocalizationSubsystem& self )
        {
            ScopedSharedLock<shared_mutex> lock{ const_cast<shared_mutex&>( test::ReflectedFieldRead::readReference<shared_mutex>( self, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<vector<string>>( self, kListLookupCultureField );
        }
        static void        setFallbackLanguage( LocalizationSubsystem& self, string_view languageCode ) { test::ReflectedMethod<void( string_view )>::call( self, kSetFallbackLanguage, languageCode ); }
        static string      getFallbackLanguage( const LocalizationSubsystem& self ) { return test::ReflectedMethod<string()>::call( self, kGetFallbackLanguage ); }
        static void        setStartupLanguage( LocalizationSubsystem& self, string_view languageCode ) { test::ReflectedMethod<void( string_view )>::call( self, kSetStartupLanguage, languageCode ); }
        static const utf8* findString( const LocalizationSubsystem& self, const hashed_string& key ) { return test::ReflectedMethod<const utf8*( const hashed_string& )>::call( self, kFindString, key ); }
        static void        clearMissingKeys( LocalizationSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kClearMissingKeys ); }
    };
} // namespace sw
