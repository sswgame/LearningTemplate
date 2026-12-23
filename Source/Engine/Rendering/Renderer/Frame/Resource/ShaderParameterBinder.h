/**
 * @file ShaderParameterBinder.h
 * @brief 리플렉션 레이아웃, 프레임 상수값, 리소스 레지스트리로 실제 GPU 바인딩을 합니다.
 * @details FrameRenderer 가 `g_ViewProj`, `g_KeyLightColor`, `g_ShadowMapIndex`(=bindless idx) 등을
 *          이름으로 채우면, 이 클래스가 ShaderBindingLayout 을 읽어 CB 바이트를 조립하고 슬롯별로 바인딩합니다.
 *          C++ 미러 struct 를 두지 않습니다. 셰이더만 고치면 자동으로 따라옵니다.
 *          엔진 상수 버퍼는 셋이다(binding_slots.hlsli 1 절). PassCB 는 패스마다 `bindGraphics` 가 올리고, ViewCB · FrameCB 는
 *          `resolveSharedConstantBuffer` 가 뷰 · 프레임마다 한 번 올려 그 뷰 · 프레임의 패스가 같은 슬롯을 건다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"

namespace sw
{
    struct BindlessIndexCheckSite;
    struct ShaderEngineCbPlan;

    class FrameResourceRegistry;
    class IRHIPassCommandList;
    class IRHIDevice;
    class EngineConstantRing;
    class EngineConstantValues;
    class ShaderBindingLayout;
    class SharedConstantBufferTable;
} // namespace sw

namespace sw
{
    /**
     * @struct EngineConstantBufferSlots
     * @brief 드로우가 거는 엔진 상수 버퍼 셋입니다. PassCB 는 이 드로우가 올릴 링 슬롯이고, ViewCB · FrameCB 는 이미 올라간 공유 슬롯입니다.
     */
    struct EngineConstantBufferSlots
    {
        RHIBufferSlice _passSlice{};
        /// @brief 버퍼마다 걸 슬롯 번호입니다. ViewCB · FrameCB 는 `ShaderParameterBinder::resolveSharedConstantBuffer` 가 뷰 · 프레임마다 한 번 올린 것이다. 이름 · 레지스터는 `shaderslot::kEngineConstantBuffers`.
        EnumArray<EngineConstantBuffer, RHIBufferSRVIndex> _arrIndex{
            makeKeyedEnumTable<EngineConstantBuffer, RHIBufferSRVIndex>( {
                                                                          { EngineConstantBuffer::Pass, kInvalidDescriptorIndex },
                                                                          { EngineConstantBuffer::View, kInvalidDescriptorIndex },
                                                                          { EngineConstantBuffer::Frame, kInvalidDescriptorIndex },
                                                                          }
              )
        };
    };

    /**
     * @struct ShaderParameterBinder
     * @brief 드로우 직전에 레이아웃을 따라 CB 바이트를 조립하고 업로드하며 슬롯별로 바인딩합니다.
     */
    struct SW_API ShaderParameterBinder
    {
        /**
         * @brief 뷰 · 프레임 상수 버퍼(@p buffer)를 @p table 의 칸 @p tableKey(배치 해시 — 리스트마다 따로 두는 백엔드는 리스트까지 섞은 값)에서 찾고,
         *        없으면 @p ring 의 슬롯을 잡아 @p plan 대로 한 번 올립니다. 올린 슬롯의 bindless 번호를 돌려준다.
         * @details 패스 문맥마다 첫 드로우에서만 부른다(`FrameRecorder::bindForDraw` 가 표의 세대로 기억한다). 바이트는 부를 때마다 이 패스의 값으로 다시 만들어
         *          표의 바이트와 견준다 — 다르면 패스가 뷰 · 프레임 칸을 고쳐 쓴 것이라 그 칸을 PassCB 로 옮기라고 알린다(`EngineConstantInfo::getBuffer`).
         *          @p plan 이 비었거나 슬롯을 못 잡으면 무효 번호다(링이 이유를 남겼다).
         */
        [[nodiscard]] static RHIBufferSRVIndex resolveSharedConstantBuffer( IRHIPassCommandList& cmd, EngineConstantBuffer buffer, const ShaderEngineCbPlan& plan, uint64 tableKey,
                                                                            const FrameResourceRegistry& registry, const EngineConstantValues& values,
                                                                            SharedConstantBufferTable& table, EngineConstantRing& ring, const hashed_string& passName );
        /** @brief 엔진 상수 버퍼 슬롯을 하나 잡았다고 셉니다(`RT.Bind.cbAcquires.*` — 프레임당 슬롯 수를 버퍼 종류마다 남긴다). */
        static void countConstantBufferAcquire( EngineConstantBuffer buffer );
        /**
         * @brief PassCB 를 @p plan 대로 만들 때 나올 바이트의 해시입니다(배치 해시를 섞는다). 값 · 레지스트리 버전이 바뀐 그리기가 칸을 새로 잡을지 가른다(`FrameRecorder::bindForDraw`).
         * @param skipAutoIndexTexture 있으면 이 역할의 자동 번호 칸은 셈에서 뺍니다. 셰이더가 그 번호를 루트 상수로 읽어 PassCB 칸은 읽지 않을 때 넘긴다.
         * @param pIndexCheck 있으면 채우는 bindless 번호를 검사합니다(`bindGraphics` 와 같다).
         * @param outBytes 해시한 바이트입니다. 이어 올릴 때 `bindGraphics` 에 넘기면 다시 채우지 않는다. 만들지 못하면 `_size` 가 0 입니다.
         */
        [[nodiscard]] static uint64 hashPassConstantBuffer( const ShaderEngineCbPlan& plan, const FrameResourceRegistry& registry, const EngineConstantValues& values,
                                                            optional<EngineTextureRole> skipAutoIndexTexture, const BindlessIndexCheckSite* pIndexCheck,
                                                            EngineConstantRing::SlotBytes& outBytes );
        /**
         * @brief 그래픽스 드로우 바인딩을 합니다.
         * @param bNativeBindless true 면 텍스처 인덱스는 이미 CB 에 기록되어 따로 바인딩할 필요가 없습니다(DX12/VK).
         *        구조버퍼는 텍스처와 달리 네이티브 bindless 여도 백엔드별로 명시 바인딩이 필요할 수 있어
         *        이 플래그로 건너뛰지 않습니다(각 백엔드의 bindStructuredBuffer 가 스스로 판단합니다).
         * @param pMaterialTextureSRV 머티리얼 텍스처 SRV 배열(shaderslot::kMaterialTextureCount 개, 서수 순).
         *        bNativeBindless 가 false 일 때만 쓰이며 t16..t31 에 바인딩됩니다. 없으면 nullptr.
         * @param engineBuffers PassCB(이 드로우가 올린다) · ViewCB · FrameCB(이미 올라갔다) 슬롯입니다. 셰이더가 읽는 버퍼만 건다.
         * @param bEngineCbUpToDate PassCB 버퍼의 바이트가 이미 이 레이아웃 · 값과 같으면 true — 올리지 않는다.
         * @param bResourcesUpToDate 위에 더해 PSO 도 같아 슬롯 상태가 그대로면 true — 리소스를 다시 걸지 않는다.
         * @param pIndexCheck 있으면 넘기는 bindless 인덱스(PassCB 의 `g_<Name>Index`, 머티리얼 텍스처, 구조 버퍼와 텍스처 슬롯)가 살아 있는
         *        슬롯인지 검사합니다(`BindlessIndexValidator`, Debug 와 Dev 전용). Shipping 에서는 무시됩니다.
         * @param pPassBytes `hashPassConstantBuffer` 가 같은 값 · 레지스트리 · 배치로 만든 바이트입니다. 없거나 비었으면 여기서 채운다.
         */
        static void bindGraphics( IRHIPassCommandList&                 cmd,
                                  const ShaderBindingLayout&           layout,
                                  const FrameResourceRegistry&         registry,
                                  const EngineConstantValues&          values,
                                  const EngineConstantBufferSlots&     engineBuffers,
                                  RHIBufferSRVIndex                    materialCb,
                                  bool                                 bNativeBindless,
                                  const RHITextureSRVIndex*            pMaterialTextureSRV = nullptr,
                                  bool                                 bEngineCbUpToDate   = false,
                                  bool                                 bResourcesUpToDate  = false,
                                  const BindlessIndexCheckSite*        pIndexCheck         = nullptr,
                                  const EngineConstantRing::SlotBytes* pPassBytes          = nullptr );
    };
} // namespace sw
