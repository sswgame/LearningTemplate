/**
 * @file FrameDecals.h
 * @brief 이번 프레임의 DBuffer 데칼입니다 — 패킷의 데칼을 거르고 텍스처를 풀어 그리기 목록과 구조 버퍼를 갖춘다. Decal 패스(`executeDecalPass`(DecalPassExecutor.cpp))가 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "shared/surface/decal_data.hlsli"

namespace sw
{
    struct RenderFramePacket;
    class IRHIDevice;
    class PathTextureSet;
    class RHIUploadPhase;

    /** @class FrameDecals @brief 이번 프레임 데칼의 그리기 목록과 구조 버퍼의 주인입니다(파일 머리말 참고). 렌더 스레드만 만지고 기록 중에는 읽기만 합니다. */
    class FrameDecals
    {
    public:
        /**
         * @brief 데칼 구조 버퍼(decal.hlsl `g_SwDecals`)의 원소 하나입니다. 칸은 셰이더와 함께 컴파일하는 `DecalData`(decal_data.hlsli) 하나에 적고 여기서는 물려받는다.
         * @details 텍스처 번호는 네이티브 bindless 면 SRV 번호, 에뮬(DX11 · GL · WebGPU)이면 머티리얼 텍스처 칸 순번(0 · 1 — 그리기의 `_arrTextureSRV` 를 그 칸에 건다)이다(MaterialTexture::sampleIndex 와 같은 뜻).
         *          별칭이 아니라 물려받는 까닭은 C++ 만 쓰는 판정(`overlaps`)이 붙어서다.
         */
        struct GPUDecal : shadermath::DecalData
        {
            /** @brief 상자(-0.5..0.5 × `_world`)가 @p frustum 과 겹치면 true 입니다(상자를 감싼 월드 AABB 로 본다 — 보수적). 밖이면 그 뷰에서 덮는 픽셀이 없다. */
            bool overlaps( const Frustum& frustum ) const
            {
                const float3 center{ _world._41, _world._42, _world._43 };
                const float3 extent{ 0.5f * ( MathUtil::abs( _world._11 ) + MathUtil::abs( _world._21 ) + MathUtil::abs( _world._31 ) ),
                                     0.5f * ( MathUtil::abs( _world._12 ) + MathUtil::abs( _world._22 ) + MathUtil::abs( _world._32 ) ),
                                     0.5f * ( MathUtil::abs( _world._13 ) + MathUtil::abs( _world._23 ) + MathUtil::abs( _world._33 ) ) };
                return frustum.overlapsBox( center - extent, center + extent );
            }
            /** @brief @p listFrustum(이번 프레임에 그리는 뷰들) 가운데 하나라도 `overlaps` 면 true 입니다. 어느 뷰에도 닿지 않는 데칼은 올리지도 그리지도 않는다(`FrameDecals::prepare`). */
            bool overlapsAny( const vector<Frustum>& listFrustum ) const
            {
                for ( const Frustum& frustum : listFrustum )
                {
                    if ( overlaps( frustum ) )
                        return true;
                }
                return false;
            }
        };
        static_assert( sizeof( GPUDecal ) == sizeof( shadermath::DecalData ), "GPUDecal 은 칸을 더하지 않는다 — 칸은 decal_data.hlsli 에 적는다" );
        /**
         * @brief 이번 프레임에 그릴 데칼 하나입니다. 값은 데칼 구조 버퍼(`getBuffer`)의 같은 번호 원소이고, Decal 패스가 텍스처가 같은 이웃끼리 인스턴스 그리기 하나로 그린다
         *        (`executeDecalPass`(DecalPassExecutor.cpp) — 네이티브 bindless 는 모두 하나).
         * @details `_arrTextureSRV` 는 에뮬 백엔드가 머티리얼 텍스처 칸에 거는 SRV 이고, 네이티브 bindless 는 검사에만 쓴다.
         *          렌더 레이어는 데칼 쪽에서 거른다(유니티 URP 데칼 프로젝터가 카메라 cullingMask 로 빠지는 자리). 받는 쪽 거르기(언리얼 bReceivesDecals)는 G버퍼에 칸이 없어 아직 없다.
         */
        struct Draw
        {
            GPUDecal           _element{};
            RHITextureSRVIndex _arrTextureSRV[shaderslot::kMaterialTextureCount]{}; ///< 기본값이 무효 번호다
            uint32             _renderLayerMask{ 1u };                              ///< 데칼의 렌더 레이어(`DecalDrawData::_renderLayerMask`). 뷰의 레이어와 겹쳐야 그 뷰에 그린다

            /** @brief 뷰 레이어 @p viewLayerMask(`RenderViewSettings::_renderLayerMask`)와 겹치면 true 입니다. */
            bool isInLayers( uint32 viewLayerMask ) const { return ( _renderLayerMask & viewLayerMask ) != 0; }

            /**
             * @brief @p listDecal 의 @p first 부터 인스턴스 그리기 하나로 묶을 끝(포함하지 않음)입니다. @p first 는 뷰에 드는 데칼이어야 한다.
             * @details 인스턴스는 `DecalFirst` 부터 이어진 원소라 뷰에 들지 않는 데칼에서 끊는다. @p bShareTextures 가 false 면(에뮬 백엔드) 텍스처가 같은 이웃끼리만 묶는다.
             */
            static uint32 findDrawRunEnd( const vector<Draw>& listDecal, uint32 first, uint32 viewLayerMask, bool bShareTextures )
            {
                const uint32 decalCount   = static_cast<uint32>( listDecal.size() );
                uint32       end          = first + 1u;
                const auto   continuesRun = [&]( uint32 index )
                { return listDecal[index].isInLayers( viewLayerMask ) && ( bShareTextures || hasSameTextures( listDecal[first], listDecal[index] ) ); };
                while ( end < decalCount && continuesRun( end ) )
                {
                    ++end;
                }
                return end;
            }

        private:
            /** @brief 두 데칼이 머티리얼 텍스처 칸에 거는 SRV 가 모두 같으면 true 입니다. */
            static bool hasSameTextures( const Draw& lhs, const Draw& rhs )
            {
                for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
                {
                    if ( lhs._arrTextureSRV[slot] != rhs._arrTextureSRV[slot] )
                        return false;
                }
                return true;
            }
        };

        FrameDecals()                                = default;
        FrameDecals( const FrameDecals& )            = delete;
        FrameDecals& operator=( const FrameDecals& ) = delete;

        /**
         * @brief (셋업) 패킷의 데칼(그리는 차례)에서 텍스처를 풀어(@p inoutPathTextures — 읽는 중이면 그 데칼은 빠진다) 그리기 목록을 만들고, 원소를 구조 버퍼에 한 번 올립니다.
         * @details 버퍼를 못 만들거나 못 올리면 그리기 목록을 비운다.
         *          @p packet 의 주 시점과 그리는 추가 뷰 어디에도 닿지 않는 데칼(`GPUDecal::overlapsAny`)은 목록에 넣지 않는다 — 올리는 바이트와 그리는 인스턴스가 씬의 데칼 수가 아니라
         *          보이는 수를 따른다(언리얼이 뷰마다 보이는 데칼 목록을 만드는 자리). 텍스처는 거르기 전에 청해, 카메라가 돌 때 다시 읽느라 데칼이 늦게 뜨지 않는다.
         * @param bHasDecalPass 파이프라인에 Decal 패스가 있다 — 없으면(포워드) 덮을 G버퍼가 없어 목록이 빈다
         */
        void prepare( const RHIUploadPhase& phase, const RenderFramePacket& packet, bool bHasDecalPass, PathTextureSet& inoutPathTextures );
        /** @brief 버퍼를 놓습니다. */
        void release( IRHIDevice* pDevice );

        /** @brief 이번 프레임에 그릴 데칼입니다(그리는 차례). 번호가 `getBuffer` 의 원소 번호다. */
        const vector<Draw>& getDraws() const { return _listDraw; }
        /** @brief 이번 프레임 데칼 원소(decal.hlsl `g_SwDecals`)입니다. */
        const RHIStructuredBuffer& getBuffer() const { return _buffer; }
        /** @brief 뷰 레이어 @p viewLayerMask 에 들고 @p frustum 에 닿는 데칼이 있으면 true 입니다. 없으면 그 뷰는 Decal 패스를 뺀다. */
        bool overlapsView( const Frustum& frustum, uint32 viewLayerMask ) const;

    private:
        vector<Draw>        _listDraw{};
        vector<GPUDecal>    _listUploadScratch{};  ///< 원소를 이어 올리는 자리 — 프레임마다 다시 잡지 않는다
        vector<Frustum>     _listFrustumScratch{}; ///< 이번 프레임에 그리는 뷰의 절두체 — 프레임마다 다시 잡지 않는다
        RHIStructuredBuffer _buffer{};
    };
} // namespace sw
