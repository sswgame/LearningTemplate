/**
 * @file LocalizationSubsystemTestAccess.h
 * @brief 테스트가 `LocalizationSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#if defined( SW_SHIPPING )
    #error "LocalizationSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LocalizationSubsystemTestAccess @brief `LocalizationSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LocalizationSubsystemTestAccess
    {
        static vector<string> getLookupChain( const LocalizationSubsystem& self )
        {
            ScopedSharedLock<shared_mutex> lock{ self._mutex };
            return self._listLookupCulture;
        }
        static void        setFallbackLanguage( LocalizationSubsystem& self, string_view languageCode ) { self.setFallbackLanguage( languageCode ); }
        static string      getFallbackLanguage( const LocalizationSubsystem& self ) { return self.getFallbackLanguage(); }
        static void        setStartupLanguage( LocalizationSubsystem& self, string_view languageCode ) { self.setStartupLanguage( languageCode ); }
        static const utf8* findString( const LocalizationSubsystem& self, const hashed_string& key ) { return self.findString( key ); }
        static void        clearMissingKeys( LocalizationSubsystem& self ) { self.clearMissingKeys(); }
    };
} // namespace sw
