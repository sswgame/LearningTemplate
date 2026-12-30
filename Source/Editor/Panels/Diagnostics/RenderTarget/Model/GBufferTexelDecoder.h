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

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"

namespace sw::editor
{
    /** @brief 풀어낸 값 하나입니다(디버그 표시가 줄 하나로 보인다). */
    struct GBufferDecodedValue
    {
        const utf8* _pName{};
        float3      _value;
        uint32      _componentCount{}; ///< 1 이면 `_value._x` 만, 3 이면 벡터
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
        /** @brief 번호의 이름입니다. 빈 값 · 표 밖 번호는 표 밖이라고 적은 글입니다. */
        [[nodiscard]] static const utf8* getShadingModelName( optional<ShadingModelID> id );
        /** @brief 칸 값을 번호로(셰이더와 같은 글 `ShadingMath::decodeShadingModel` — 위 채널 비트는 버린다). 표 밖 값이면 비어 있습니다. */
        [[nodiscard]] static optional<ShadingModelID> decodeShadingModel( float32 encoded );
    };
} // namespace sw::editor
