/**
 * @file AssetPinSetTestAccess.h
 * @brief 테스트가 `AssetPinSet` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/File/PathUtil.h"

#include "Engine/Data/Asset/PreloadJob.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "AssetPinSetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetPinSetTestAccess @brief `AssetPinSet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetPinSetTestAccess
    {
        static constexpr const utf8* kMapEntryField = "_mapEntry";
        static constexpr const utf8* kPinnedBytesField = "_pinnedBytes";

        static bool contains( const AssetPinSet& self, string_view path )
        {
            return test::ReflectedFieldRead::readReference<LRUCache<string, AssetPinSet::Entry>>( self, kMapEntryField ).find( PathUtil::normalizePath( path ).str() ) != nullptr;
        }
        static size_t getCount( const AssetPinSet& self ) { return test::ReflectedFieldRead::readReference<LRUCache<string, AssetPinSet::Entry>>( self, kMapEntryField ).size(); }
        static uint64 getPinnedBytes( const AssetPinSet& self ) { return test::ReflectedFieldRead::read<uint64>( self, kPinnedBytesField ); }
    };
} // namespace sw
