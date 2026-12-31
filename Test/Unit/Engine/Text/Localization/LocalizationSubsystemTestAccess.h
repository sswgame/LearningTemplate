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
        static constexpr const utf8* kLookupField = "_lookup";
        static constexpr const utf8* kMissingKeysField = "_missingKeys";
        static constexpr const utf8* kUserLanguageField = "_userLanguage";
        static constexpr const utf8* kSetFallbackLanguage ="setFallbackLanguage";
        static constexpr const utf8* kGetFallbackLanguage = "getFallbackLanguage";
        static constexpr const utf8* kSetStartupLanguage = "setStartupLanguage";

        static vector<string> getLookupChain( const LocalizationSubsystem& self )
        {
            shared_lock<spin_lock> lock{ const_cast<spin_lock&>( test::ReflectedFieldRead::readReference<spin_lock>( self, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<LocalizationLookup>( self, kLookupField ).getLookupCultures();
        }
        /** @brief 지금까지 빠진 키입니다(`MissingKeyTracker::collectKeys`). */
        static vector<string> collectMissingKeys( const LocalizationSubsystem& self ) { return test::ReflectedFieldRead::readReference<LocalizationSubsystem::MissingKeyTracker>( self, kMissingKeysField ).collectKeys(); }
        /** @brief `setUserLanguage` 가 적어 둔 사용자 언어입니다(빈 값은 게임 기본). */
        static string getUserLanguage( const LocalizationSubsystem& self ) { return test::ReflectedFieldRead::readReference<string>( self, kUserLanguageField ); }
        static void   setFallbackLanguage( LocalizationSubsystem& self, string_view languageCode ) { test::ReflectedMethod<void( string_view )>::call( self, kSetFallbackLanguage, languageCode ); }
        static string getFallbackLanguage( const LocalizationSubsystem& self ) { return test::ReflectedMethod<string()>::call( self, kGetFallbackLanguage ); }
        static void   setStartupLanguage( LocalizationSubsystem& self, string_view languageCode ) { test::ReflectedMethod<void( string_view )>::call( self, kSetStartupLanguage, languageCode ); }
    };
} // namespace sw
