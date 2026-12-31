/**
 * @file TexturePreviewViewModel.h
 * @brief 텍스처 미리보기 창의 모델 — 임포트한 DDS 읽기, 고른 채널 · 밉, 다시 임포트하면 따라 읽기, 보일 이미지 만들기. ImGui 를 모릅니다.
 * @details 원본 이미지(`raw/<x>/textures/<y>.png`)를 열어도 엔진이 읽는 DDS 를 보인다 — 임포트 설정이 화면의 결과를 어떻게 바꿨는지 보는 창이다(언리얼 Texture 에디터 · 유니티 텍스처 인스펙터 미리보기).
 *          임포트 설정은 Inspector 의 Import Settings 절 하나가 고친다(되돌리기 · `.meta` 쓰기가 거기 있다). 이 창에 둘째 편집기를 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/Texture/DecodedTextureMip.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Job/EditorDocumentReadJob.h"
#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewParams.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"

#include "Engine/Data/Asset/Image/DDSLoader.h"

namespace sw
{
    class StopToken;
} // namespace sw

namespace sw::editor
{
    struct EditorDocumentPreparedRead;

    /** @brief 읽기 단계가 채우는 새 문서입니다. */
    struct TexturePreviewDocument
    {
        shared_ptr<const DDSImageData> _pImage;             ///< 읽은 DDS. 아직 임포트하지 않은 원본이면 nullptr
        string                         _importedPath;       ///< 읽은 DDS 의 에셋 id
        DiskPath                       _diskPath;           ///< 그 디스크 자리
        uint64                         _contentHash{ 0 };   ///< 읽기 앞에 잰 내용 해시(그 사이 바뀐 파일은 다음 갱신이 본다)
        uint64                         _contentSerial{ 0 }; ///< 해시를 잰 때의 감시 변경 번호
    };

    /**
     * @class TexturePreviewViewModel
     * @brief 텍스처 미리보기 창의 상태와 명령입니다. 파일 머리말 참고.
     * @details 파일 읽기와 밉 풀기는 워커가 하고(4 MB DDS 의 해시 · 읽기만으로 6 ms 였고, 큰 BC7 밉은 한 프레임을 넘긴다), 채널 고르기는 풀어 둔 텍셀을 다시 옮길 뿐이라 게임 스레드가 바로 한다.
     *          채널 · 밉 고름은 보기 상태라 되돌리기에 남기지 않는다.
     */
    class TexturePreviewViewModel final : public EditorDocumentModel<TexturePreviewDocument>
    {
    public:
        /** @brief 창이 그리는 값입니다. */
        struct State
        {
            string              _importedPath;
            string              _formatName;            ///< DXGI 형식 이름(`DDSFormatRow::_pName`)
            void*               _pTextureID{ nullptr }; ///< 보일 이미지. 풀기 전이거나 풀 수 없으면 nullptr
            uint64              _dataBytes{ 0 };        ///< 픽셀 바이트 전체(층 · 밉 모두)
            uint32              _format{ 0 };           ///< DXGI 형식 번호
            uint32              _width{ 0 };
            uint32              _height{ 0 };
            uint32              _depth{ 1 };
            uint32              _layerCount{ 1 }; ///< 배열 원소 × 큐브 면. 보이는 것은 첫 층이다
            uint32              _mipCount{ 0 };   ///< 0 이면 읽은 텍스처가 없다
            uint32              _mip{ 0 };        ///< 고른 밉
            uint32              _mipWidth{ 0 };
            uint32              _mipHeight{ 0 };
            uint32              _imageWidth{ 0 };                      ///< 다 만든 이미지의 폭. 푸는 동안과 풀 수 없으면 0 이다
            RenderTargetChannel _channel{ RenderTargetChannel::RGBA }; ///< 고른 채널
            uint8               _bUndecodable{ SW_FALSE };             ///< CPU 가 풀 수 없는 형식이다(ASTC · ETC2)
        };

        TexturePreviewViewModel();

        /** @brief @p assetPath 가 이 창이 여는 텍스처면 true 입니다 — DDS 자신이거나 임포트하는 자리가 있는 원본 이미지다. */
        [[nodiscard]] static bool isTextureDocument( string_view assetPath );

        /**
         * @brief 문서 @p path 를 워커에서 읽어 두고, 다 읽었으면 true 입니다. 그리기마다 부른다. 이어지는 `loadDocument( path )` 하나가 읽어 둔 것을 가져간다. 빈 경로는 바로 true 다.
         * @details 읽기 잡은 하나다 — 문서를 여는 동안에는 `gather` 를 부르지 않는다(둘이 서로의 읽기를 갈아치운다).
         * @param outPrepared 워커가 읽기 앞에 잰 디스크 기준. 이 문서에는 글이 없다.
         */
        [[nodiscard]] bool prepareRead( string_view path, EditorDocumentPreparedRead& outPrepared );

        /** @brief 바뀐 파일을 다시 읽고(워커) 이미지를 맞춘 뒤 @p outState 를 채웁니다(그리기 앞에 프레임마다 한 번). */
        void gather( State& outState );
        /** @brief 보일 채널을 고릅니다. */
        void setChannel( RenderTargetChannel channel );
        /** @brief 볼 밉을 고릅니다. 마지막 밉을 넘으면 마지막 밉입니다. */
        void setMip( uint32 mip );
        /** @brief 읽은 바이트 · 푼 밉 · 이미지와 도는 잡을 놓습니다(창이 닫힐 때, 에디터 범위가 내려가기 앞). 연 경로와 채널 · 밉 고름은 남고, 다음 `gather` 가 파일을 다시 읽는다. */
        void releaseTexture();

    private:
        /** @brief 읽기 잡의 입력입니다. 에디터 범위에서 풀 것(디스크 자리 · 감시 변경 번호)은 게임 스레드가 `_document` 에 채운다. */
        struct ReadRequest
        {
            string                 _path{};
            optional<DiskPath>     _sourcePath{}; ///< 연 문서 자신의 디스크 자리(원본 이미지일 수 있다). 디스크 기준을 여기서 잰다
            TexturePreviewDocument _document{};
        };

        /** @brief 읽기 잡의 결과입니다. */
        struct PreparedRead
        {
            string                      _path{};
            optional<AssetReadBaseline> _baseline{};
            TexturePreviewDocument      _document{};
            ReadResult                  _result{ ReadResult::Invalid };
        };

        /** @brief 밉 풀기 잡의 입력입니다. */
        struct DecodeInput
        {
            shared_ptr<const DDSImageData> _pImage;
            uint32                         _mip{ 0 };
        };

        /** @brief 밉 풀기 잡의 결과입니다. */
        struct DecodeResult
        {
            DecodedTextureMip _mip;
            bool              _bDecoded{ false };
        };

        expected<ReadResult, string> readDocument( string_view path, TexturePreviewDocument& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, TexturePreviewDocument&& staged, ReadResult result ) noexcept override;

        /** @brief 문서 @p path 가 보일 DDS 의 id · 디스크 자리 · 감시 변경 번호를 채운, 아직 읽지 않은 문서입니다(게임 스레드). */
        static TexturePreviewDocument makeDocument( string_view path );
        /** @brief @p inoutDocument 의 파일을 해시하고 읽습니다. 파일만 만져 어느 스레드에서나 부른다. 아직 임포트하지 않았으면 `Missing` 입니다. */
        static ReadResult readTexture( TexturePreviewDocument& inoutDocument );
        /** @brief 읽기 잡의 워커 본문입니다. */
        static optional<PreparedRead> readInBackground( const ReadRequest& request, const StopToken& stopToken );
        /** @brief 워커가 도는 동안 끝난 결과를 받을 프레임이 오게 합니다(에디터 유휴로 들지 않는다). */
        static void requestNextFrame();

        /** @brief 연 DDS 의 내용이 디스크에서 바뀌었으면(다시 임포트 · 되돌리기) 다시 읽습니다. 읽는 동안은 앞 텍스처를 둔다. */
        void reloadIfFileChanged();
        /** @brief 풀 밉이 바뀌었으면 잡을 내고, 끝난 결과나 바뀐 채널로 이미지를 만듭니다. */
        void syncImage();
        /** @brief 풀어 둔 밉과 고른 채널로 RGBA8 을 만들어 겁니다. */
        void rebuildImage();
        /** @brief 고를 수 있는 마지막 밉입니다. 읽은 텍스처가 없으면 0 입니다. */
        uint32 getLastMip() const;
        /** @brief 밉을 푸는 워커 본문입니다. */
        static optional<DecodeResult> decodeMip( const DecodeInput& input, const StopToken& stopToken );

    private:
        using ReadJob   = EditorDocumentReadJob<ReadRequest, PreparedRead>;
        using DecodeJob = EditorBackgroundJob<DecodeInput, DecodeResult>;

        TexturePreviewDocument _document;
        string                 _documentPath; ///< 연 문서의 에셋 id(원본일 수 있다)
        RenderTargetViewParams _viewParams;   ///< 채널만 쓴다(노출 · 범위는 렌더 타깃 창의 일이다)
        DecodedTextureMip      _decodedMip;   ///< 지금 밉을 푼 것. 푸는 동안은 비어 있다
        EditorViewCPUImage     _image;
        mutable ReadJob        _readJob; ///< `readDocument` 는 연 문서를 바꾸지 않는 const 이지만 읽어 둔 것은 거기서 가져간다
        DecodeJob              _decodeJob;
        uint32                 _mip;
        uint32                 _imageWidth;
        uint8                  _bReloading   : 1; ///< 디스크에서 바뀐 연 문서를 워커가 다시 읽는 중이다
        uint8                  _bDecodeDirty : 1; ///< 문서나 밉이 바뀌어 다시 풀어야 한다
        uint8                  _bImageDirty  : 1; ///< 푼 밉이나 채널이 바뀌어 이미지를 다시 만들어야 한다
        uint8                  _bUndecodable : 1;
        [[maybe_unused]] uint8 _reserved     : 4;
    };
} // namespace sw::editor
