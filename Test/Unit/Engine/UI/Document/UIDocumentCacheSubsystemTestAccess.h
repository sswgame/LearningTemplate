/**
 * @file UIDocumentCacheSubsystemTestAccess.h
 * @brief 테스트가 `UIDocumentCacheSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetIndex.h"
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

        static void registerMemoryDocument( UIDocumentCacheSubsystem& self, string_view path, string_view text ) { registerMemoryText( test::ReflectedFieldRead::edit<UITextAssetCache>( self, kDocumentsField ), path, text ); }

        /** @brief 파일 대신 읽을 텍스트를 경로에 넣습니다. 그 경로를 읽기 전에 부른다(읽어 둔 에셋은 버리지 않는다). */
        static void registerMemoryText( UITextAssetCache& cache, string_view path, string_view text )
        {
            test::ReflectedFieldRead::edit<unordered_map<string, string>>( cache, "_mapPathToMemoryText" )[AssetIndex::toCacheKey( path )] = string( text );
        }
    };
} // namespace sw
