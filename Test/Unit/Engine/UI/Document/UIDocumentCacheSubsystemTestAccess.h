/**
 * @file UIDocumentCacheSubsystemTestAccess.h
 * @brief 테스트가 `UIDocumentCacheSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "UIDocumentCacheSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UIDocumentCacheSubsystemTestAccess @brief `UIDocumentCacheSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIDocumentCacheSubsystemTestAccess
    {
        static constexpr const utf8* kDocumentsField = "_documents";

        static void registerMemoryDocument( UIDocumentCacheSubsystem& self, string_view path, string_view text ) { test::ReflectedFieldRead::edit<UITextAssetCache>( self, kDocumentsField ).registerMemoryText( path, text ); }
    };
} // namespace sw
