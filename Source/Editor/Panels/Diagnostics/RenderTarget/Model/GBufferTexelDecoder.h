/**
 * @file GBufferTexelDecoder.h
 * @brief G버퍼 첨부에서 읽은 텍셀을 명세(`GBufferLayout`)의 뜻으로 풉니다. 렌더 타깃 창의 픽셀 값 줄이 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewParams.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"

namespace sw
{
    struct RenderTargetReadback;
} // namespace sw

namespace sw::editor
{
    /** @brief 풀어낸 값 하나입니다(디버그 표시가 줄 하나로 보인다). */
    struct GBufferDecodedValue
    {
        const utf8* _pName{};
        float3      _value;
        uint32      _componentCount{}; ///< 1 이면 `_value._x` 만, 3 이면 벡터
    };

    /** @struct GBufferTile @brief 첨부 하나에서 나눠 보일 그림 하나입니다(색 세 채널, 노멀, 속도, 또는 값 하나). */
    struct GBufferTile
    {
        const utf8*        _pName{};
        uint32             _channel{};      ///< 첫 채널
        uint32             _channelCount{}; ///< 3 이면 색, 2 면 채널 쌍(노멀 · 속도), 1 이면 값 하나
        GBufferChannelType _type{};
    };

    /** @struct GBufferTexelDecoder @brief G버퍼 텍셀 풀기입니다. 셰이더 읽기와 같은 식을 쓴다. */
    struct GBufferTexelDecoder
    {
        /** @brief 이름의 첨부 명세입니다. G버퍼 첨부가 아니면 nullptr 입니다. */
        static const GBufferLayout::AttachmentDesc* findAttachment( string_view name );
        /**
         * @brief 첨부 @p desc 에서 읽은 텍셀 @p raw(포맷대로 푼 float4)를 뜻 있는 값으로 풉니다 — 노멀은 옥타헤드럴을 풀어 단위 벡터, 셰이딩 모델은 번호(이름은 값 줄의 이름)입니다.
         * @details 셰이더 읽기와 같은 식이다(`OctahedralNormal::decodeOctant` — 셰이더 `Octahedral::decode` 와 같다). 먼저 출력 목록을 비운다.
         */
        static void decodeTexel( const GBufferLayout::AttachmentDesc& desc, const float4& raw, vector<GBufferDecodedValue>& outListValue );
        /** @brief 첨부 @p desc 를 나눠 볼 그림으로 가릅니다. 명세의 채널을 훑으므로 명세에 채널을 더하면 그림도 는다. 먼저 출력 목록을 비운다. */
        static void collectTiles( const GBufferLayout::AttachmentDesc& desc, vector<GBufferTile>& outListTile );
        /**
         * @brief 읽은 첨부 @p readback(포맷 @p format)에서 그림 @p tile 을 가로 @p width 이하로 솎아 만듭니다(가장 가까운 텍셀). 비율은 원본과 같다.
         * @details 노멀은 [-1, 1] 을 색으로, 셰이딩 모델은 번호마다 다른 색으로, 속도는 그림 안에서 가장 큰 값을 끝으로 삼아 가운데 회색(멈춤)에서 벌어지게 보인다.
         * @return 포맷을 풀 수 없거나 바이트가 모자라면 false 입니다.
         */
        [[nodiscard]] static bool tryMakeTileImage( const RenderTargetReadback& readback, RHIFormat format, const GBufferTile& tile, uint32 width, RenderTargetViewParams::PreviewImage& outImage );
        /** @brief 번호의 이름입니다. 빈 값 · 표 밖 번호는 표 밖이라고 적은 글입니다. */
        [[nodiscard]] static const utf8* getShadingModelName( optional<ShadingModelID> id );
        /** @brief 칸 값을 번호로(셰이더와 같은 글 `ShadingModelPacking::decodeShadingModel` — 위 채널 비트는 버린다). 표 밖 값이면 비어 있습니다. */
        [[nodiscard]] static optional<ShadingModelID> decodeShadingModel( float32 encoded );

    private:
        /** @brief 채널 값 @p value 를 그림의 색으로 바꿉니다. @p peak 는 그림 안 속도의 가장 큰 크기입니다. */
        [[nodiscard]] static float4 shadeTile( const GBufferTile& tile, const float3& value, float32 peak );
    };
} // namespace sw::editor
