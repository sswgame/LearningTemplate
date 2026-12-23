/**
 * @file RenderTargetInfo.h
 * @brief 렌더 타깃 목록 · CPU 읽기 결과의 값 형식입니다. 레지스트리 서비스(`RenderTargetRegistrySubsystem`) 없이 값만 보는 곳(에디터 창의 ViewState)이 이 헤더를 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    /**
     * @struct RenderTargetInfo
     * @brief 렌더 타깃 하나의 표시용 정보입니다. 값으로만 이루어져 스레드 사이 복사가 안전합니다.
     */
    struct RenderTargetInfo
    {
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
        optional<int32> _firstPass;              ///< 이 첨부가 처음 쓰이는 패스 번호(파이프라인 순서 — 수명의 시작, 쓰이지 않으면 비어 있다)
        optional<int32> _lastPass;               ///< 마지막으로 쓰이는 패스 번호(수명의 끝)
        uint8           _bDepth{ SW_FALSE };     ///< 깊이 첨부면 1입니다. 미리보기가 색으로 나오지 않습니다
        uint8           _bPresented{ SW_FALSE }; ///< 화면에 나가는 첨부면 1입니다(Present 패스의 입력)
    };
} // namespace sw

namespace sw
{
    /**
     * @struct RenderTargetReadback
     * @brief 렌더 타깃 하나를 CPU 로 읽은 결과입니다(에디터 렌더 타깃 창의 채널 보기, 깊이 보기, 픽셀 값에 씁니다).
     * @details 바이트 배치는 `RHITransferUtil::readbackTexture2DAndWait` 그대로입니다. 깊이는 `kRHIDepthReadbackFormat`(0..1 float32)입니다.
     */
    struct SW_API RenderTargetReadback
    {
        vector<uint8>     _byte;                   ///< `_mip` 밉 첫 면의 픽셀(행 사이에 빈틈이 없습니다)
        RHITextureMipSpan _layout{};               ///< 크기와 행 바이트
        RHITextureHandle  _texture{ 0 };           ///< 읽은 텍스처
        uint32            _mip{ 0 };               ///< 읽은 밉
        uint32            _serial{ 0 };            ///< 요청 번호(`requestReadback` 이 돌려준 값)
        uint8             _bSucceeded{ SW_FALSE }; ///< 읽기에 성공했으면 1

        // 픽셀 풀기 — 에디터 렌더 타깃 창의 픽셀 값, `gpu.inspect`, 이미지 저장(`RenderTargetImageFile`)이 같은 함수를 쓴다.
        /** @brief 텍셀 하나(그 포맷의 바이트, 정렬 무관)를 float4 로 푸는 함수입니다. 없는 채널은 0, 없는 알파는 1 입니다. */
        using TexelDecoder = float4 ( * )( const uint8* pTexel );
        /** @brief @p format 의 텍셀 풀기 함수입니다. 풀 수 없는 포맷(D24 · 블록 압축 · Unknown)이면 nullptr 입니다. 픽셀 루프 밖에서 한 번 고릅니다. */
        [[nodiscard]] static TexelDecoder findTexelDecoder( RHIFormat format );
        /** @brief CPU 로 읽은 값을 풀 수 있는 포맷이면 true 입니다. 블록 압축과 Unknown 은 해당하지 않습니다. 깊이는 항상 true 입니다. */
        [[nodiscard]] static bool isDecodableFormat( RHIFormat format, bool bDepth );
        /** @brief 포맷이 가진 채널 수를 반환합니다. 깊이는 1 입니다. 픽셀 값 행에 몇 개를 적을지 정합니다. */
        [[nodiscard]] static uint32 getChannelCount( RHIFormat format, bool bDepth );

        /**
         * @struct TexelReader
         * @brief 이미지 하나의 풀기 함수 · 픽셀 크기를 골라 둔 것입니다. 픽셀을 훑는 곳이 루프 밖에서 한 번 만듭니다(바이트는 빌립니다).
         */
        struct TexelReader
        {
            const uint8* _pData{ nullptr };
            size_t       _byteCount{ 0 };
            TexelDecoder _pDecode{ nullptr }; ///< 풀 수 없는 포맷이면 nullptr
            uint32       _width{ 0 };
            uint32       _height{ 0 };
            uint32       _rowBytes{ 0 };
            uint32       _bytesPerPixel{ 0 };

            /** @brief `readPixel` 과 같은 답입니다. */
            [[nodiscard]] bool read( uint32 x, uint32 y, float4& outValue ) const
            {
                const bool bOutside = x >= _width || y >= _height;
                if ( _pDecode == nullptr || bOutside )
                    return false;
                const size_t offset = static_cast<size_t>( y ) * _rowBytes + static_cast<size_t>( x ) * _bytesPerPixel;
                if ( offset + _bytesPerPixel > _byteCount )
                    return false;
                outValue = _pDecode( _pData + offset );
                return true;
            }
        };
        /** @brief @p byte(배치 @p layout)를 읽을 `TexelReader` 입니다. @p byte 보다 오래 들지 않습니다. */
        [[nodiscard]] static TexelReader makeTexelReader( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth );

        /**
         * @brief 픽셀 (@p x, @p y) 의 값을 float4 로 풉니다. 없는 채널은 0, 없는 알파는 1 입니다. 여러 픽셀은 `makeTexelReader` 로 읽습니다.
         * @return 포맷을 풀 수 없거나 좌표나 바이트가 범위 밖이면 false 입니다.
         */
        [[nodiscard]] static bool readPixel( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, uint32 x, uint32 y,
                                             float4& outValue );
    };
} // namespace sw
