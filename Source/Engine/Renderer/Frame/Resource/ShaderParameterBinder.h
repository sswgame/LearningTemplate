/**
 * @file ShaderParameterBinder.h
 * @brief 리플렉션 레이아웃, 프레임 상수값, 리소스 레지스트리로 실제 GPU 바인딩을 합니다.
 * @details FrameRenderer 가 `g_ViewProj`, `g_World`, `g_KeyLightColor`, `g_ShadowMapIndex`(=bindless idx) 등을
 *          이름으로 채우면, 이 클래스가 ShaderBindingLayout 을 읽어 CB 바이트를 조립하고 슬롯별로 바인딩합니다.
 *          C++ 미러 struct 를 두지 않습니다. 셰이더만 고치면 자동으로 따라옵니다.
 */
#pragma once
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Foundation/RHIDescriptorIndex.h"
#include "Engine/Graphics/RHI/RHIConstantBuffer.h"

namespace sw
{
    struct BindlessIndexCheckSite;

    class FrameResourceRegistry;
    class IRHIPassCommandList;
    class IRHIDevice;
    class PassConstantValues;
    class ShaderBindingLayout;
} // namespace sw

namespace sw
{
    /**
     * @struct ShaderParameterBinder
     * @brief 드로우 직전에 레이아웃을 따라 CB 바이트를 조립하고 업로드하며 슬롯별로 바인딩합니다.
     */
    struct SW_API ShaderParameterBinder
    {
        /**
         * @brief 그래픽스 드로우 바인딩을 합니다.
         * @param bNativeBindless true 면 텍스처 인덱스는 이미 CB 에 기록되어 따로 바인딩할 필요가 없습니다(DX12/VK).
         *        구조버퍼는 텍스처와 달리 네이티브 bindless 여도 백엔드별로 명시 바인딩이 필요할 수 있어
         *        이 플래그로 건너뛰지 않습니다(각 백엔드의 bindStructuredBuffer 가 스스로 판단합니다).
         * @param pMaterialTextureSRV 머티리얼 텍스처 SRV 배열(shaderslot::kMaterialTextureCount 개, 서수 순).
         *        bNativeBindless 가 false 일 때만 쓰이며 t16..t31 에 바인딩됩니다. 없으면 nullptr.
         * @param bEngineCbUpToDate 엔진 CB 버퍼의 바이트가 이미 이 레이아웃 · 값과 같으면 true — 올리지 않는다.
         * @param bResourcesUpToDate 위에 더해 PSO 도 같아 슬롯 상태가 그대로면 true — 리소스를 다시 걸지 않는다.
         * @param pIndexCheck 있으면 넘기는 bindless 인덱스(엔진 CB 의 `g_<Name>Index`, 머티리얼 텍스처, 구조 버퍼와 텍스처 슬롯)가 살아 있는
         *        슬롯인지 검사합니다(`BindlessIndexValidator`, Debug 와 Dev 전용). Shipping 에서는 무시됩니다.
         */
        static void bindGraphics( IRHIPassCommandList&          cmd,
                                  const ShaderBindingLayout&    layout,
                                  const FrameResourceRegistry&  registry,
                                  const PassConstantValues&     values,
                                  RHIBufferHandle               engineCb,
                                  RHIBufferSRVIndex             engineCbIndex,
                                  RHIBufferSRVIndex             materialCb,
                                  bool                          bNativeBindless,
                                  const RHITextureSRVIndex*     pMaterialTextureSRV = nullptr,
                                  bool                          bEngineCbUpToDate   = false,
                                  bool                          bResourcesUpToDate  = false,
                                  const BindlessIndexCheckSite* pIndexCheck         = nullptr );
    };
} // namespace sw
