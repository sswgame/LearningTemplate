/**
 * @file IShaderResourceSink.h
 * @brief 셰이더에 넘기는 bindless 번호와 구조 버퍼의 원소 크기를 알리는 창구입니다. 런타임은 알리기만 하고 받는 쪽이 무엇을 하는지 모른다.
 * @details 받는 쪽은 하나이고 개발 모듈이 기동 때 건다. 걸리지 않았으면 알리지 않는다. 배포 구성은 대상이 빈 형식이라(`build::PresentInDev`) `get()` 이 컴파일 때 nullptr 이고
 *          알리는 분기가 모두 접힌다. 병렬 기록 스레드에서 동시에 알린다 — 받는 쪽은 스레드 안전해야 한다. 모든 호출이 인터페이스를 하나 더 타지 않게 RHI 전체를
 *          감싸지 않고 이 알림만 둔다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/RHIDescriptorIndex.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class IShaderResourceSink
     * @brief 셰이더가 읽을 자원의 번호 · 원소 크기를 받는 출력입니다.
     */
    class IShaderResourceSink
    {
    public:
        using Target = Subscription::Target<build::PresentInDev<IShaderResourceSink>, Subscription::Capacity::Single>;

        /** @brief 받는 쪽을 거는 대상입니다. 처음은 비어 있고, 이미 걸려 있으면 `bind` 가 단언한다. */
        static Target& getTarget() { return s_target; }

        virtual ~IShaderResourceSink() = default;

        /** @brief 구조 버퍼 SRV @p buffer 를 원소 @p elementSize 바이트로 만들었습니다. */
        virtual void onStructuredViewCreated( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 elementSize ) = 0;
        /** @brief 구조 버퍼 SRV @p buffer 를 놓습니다. 번호는 다른 버퍼에 다시 쓰인다. */
        virtual void onStructuredViewReleased( const IRHIDevice& device, RHIBufferSRVIndex buffer ) = 0;
        /**
         * @brief 셰이더에 넘기는 텍스처 번호입니다. 없으면 `kInvalidDescriptorIndex` 입니다.
         * @param fieldName 셰이더 쪽 이름(`g_ShadowMapIndex`, `MaterialTexture`)
         * @param element   같은 이름의 몇 번째인가(머티리얼 텍스처 서수). 하나뿐이면 0
         */
        virtual void onShaderTextureIndex( const IRHIDevice& device, RHITextureSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) = 0;
        /** @brief 셰이더에 넘기는 버퍼 번호입니다. 인자는 `onShaderTextureIndex` 와 같다. */
        virtual void onShaderBufferIndex( const IRHIDevice& device, RHIBufferSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) = 0;
        /** @brief 셰이더가 원소 @p shaderElementSize 바이트(리플렉션, 모르면 0)로 선언한 칸에 구조 버퍼 @p buffer 를 겁니다. */
        virtual void onShaderElementSize( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 shaderElementSize, const hashed_string& passName, const hashed_string& fieldName ) = 0;

    private:
        static SW_API Target s_target;
    };
} // namespace sw
