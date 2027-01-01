/**
 * @file RenderTargetInfo.h
 * @brief 렌더 타깃 목록의 값 형식입니다. 렌더러가 채워 개발 검사(`IRenderFrameValidator::publishRenderTargets`)에 넘기고, 에디터 창의 ViewState 가 값으로 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    /**
     * @struct RenderTargetInfo
     * @brief 렌더 타깃 하나의 표시용 정보입니다. 값으로만 이루어져 스레드 사이 복사가 안전합니다.
     */
    struct RenderTargetInfo
    {
        /** @brief 깊이로 붙인 패스의 이름 뒤에 다는 글입니다(`_listProducer`). */
        static constexpr const utf8* kDepthProducerSuffix = " (depth)";

        string           _name;         ///< 파이프라인 XML 의 첨부 이름(검색 키이기도 합니다)
        RHITextureHandle _texture{ 0 }; ///< RHI 텍스처 핸들(generation 이 들어 있어 죽은 핸들은 걸러집니다)
        uint32           _width{ 0 };
        uint32           _height{ 0 };
        RHIFormat        _format{ RHIFormat::R8G8B8A8_UNORM };
        uint32           _mipCount{ 1 }; ///< 밉 수(렌더 타깃 창이 밉을 골라 읽는다 — 1 이면 고르기가 없다)
        /** @brief 이 첨부에 쓰는 패스(파이프라인 순서, 깊이로 붙인 패스는 `이름 (depth)`)입니다. 그래픽 문제의 원인을 거슬러 찾는다. */
        vector<string> _listProducer;
        /** @brief 이 첨부를 읽는 패스(파이프라인 순서)입니다. */
        vector<string>  _listConsumer;
        string          _lastWriterPass;         ///< 마지막으로 싣는 프레임에 이 첨부의 색을 마지막으로 쓴 도는 패스입니다. 비활성인 패스는 `_listProducer` 에만 있다. 쓴 패스가 없으면 빈다
        optional<int32> _firstPass;              ///< 이 첨부가 처음 쓰이는 패스 번호(파이프라인 순서 — 수명의 시작, 쓰이지 않으면 비어 있다)
        optional<int32> _lastPass;               ///< 마지막으로 쓰이는 패스 번호(수명의 끝)
        uint8           _bDepth{ SW_FALSE };     ///< 깊이 첨부면 1입니다. 미리보기가 색으로 나오지 않습니다
        uint8           _bPresented{ SW_FALSE }; ///< 화면에 나가는 첨부면 1입니다(Present 패스의 입력)
    };
} // namespace sw
