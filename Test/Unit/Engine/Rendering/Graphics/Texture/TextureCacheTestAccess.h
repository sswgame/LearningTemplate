/**
 * @file TextureCacheTestAccess.h
 * @brief 테스트가 `TextureCache` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TextureCacheTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 텍스처 캐시 안을 보는 테스트 창구입니다(`PROPERTY( Transient )` 칸을 읽는다). */
    struct TextureCacheTestAccess
    {
        static constexpr const utf8* kGetBoundDevice = "getBoundDevice";
        static constexpr const utf8* kReleasePlaceholderTextures = "releasePlaceholderTextures";

        static constexpr const utf8* kRenderTargetDeclarationField = "_mapRenderTargetDeclaration";

        /** @brief 남은 렌더 타깃 선언 수입니다. 이 테스트 스레드만 선언을 고쳐 잠금 없이 읽는다(로드 스레드는 읽기만 한다). */
        static size_t getRenderTargetDeclarationCount( const TextureCache& cache )
        {
            return test::ReflectedFieldRead::readReference<unordered_map<string, TextureCache::RenderTargetDeclaration>>( cache, kRenderTargetDeclarationField ).size();
        }
        static IRHIDevice* getBoundDevice( const TextureCache& self ) { return test::ReflectedMethod<IRHIDevice*()>::call( self, kGetBoundDevice ); }
        static void        releasePlaceholderTextures( TextureCache& self ) { test::ReflectedMethod<void()>::call( self, kReleasePlaceholderTextures ); }
    };
} // namespace sw
