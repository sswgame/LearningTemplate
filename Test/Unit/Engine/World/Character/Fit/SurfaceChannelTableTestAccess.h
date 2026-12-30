/**
 * @file SurfaceChannelTableTestAccess.h
 * @brief 테스트가 `SurfaceChannelTable` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SurfaceChannelTableTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SurfaceChannelTableTestAccess @brief `SurfaceChannelTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurfaceChannelTableTestAccess
    {
        static constexpr const utf8* kReadRoot = "readRoot";

        static bool loadFromDetachedText( SurfaceChannelTable& self, string_view xmlText, string_view sourceName )
        {
            return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "SurfaceChannels", self, []( SurfaceChannelTable& staged, const XMLNode& root, CharacterDataReader& reader )
            { test::ReflectedMethod<void( const XMLNode&, CharacterDataReader& )>::call( staged, kReadRoot, root, reader ); } );
        }
    };
} // namespace sw
