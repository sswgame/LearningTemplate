#include "pch.h"

#include "Editor/Panels/Asset/Texture/Model/TexturePreviewViewModel.h"

#include "Core/Concurrency/StopToken.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 감시 변경 번호가 갖지 않는 값입니다 — 놓은 문서를 다음 갱신이 다시 읽게 한다. */
        constexpr uint64 kUnseenContentSerial = std::numeric_limits<uint64>::max();
    } // namespace

    TexturePreviewViewModel::TexturePreviewViewModel()
        : _document{}
        , _documentPath{}
        , _viewParams{}
        , _decodedMip{}
        , _image{ "editor/texturepreview" }
        , _decodeJob{}
        , _mip{ 0 }
        , _imageWidth{ 0 }
        , _bDecodeDirty{ SW_FALSE }
        , _bImageDirty{ SW_FALSE }
        , _bUndecodable{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool TexturePreviewViewModel::isTextureDocument( string_view assetPath )
    {
        return PathUtil::hasExtension( TextureImporter::resolveTextureAsset( assetPath ), TextureImporter::kImportedExtension );
    }

    void TexturePreviewViewModel::gather( TexturePreviewViewState& outState )
    {
        reloadIfFileChanged();
        syncImage();
        _image.sync();

        outState                   = TexturePreviewViewState{};
        outState._importedPath     = _document._importedPath;
        outState._channel          = _viewParams._channel;
        const DDSImageData* pImage = _document._pImage.get();
        if ( pImage == nullptr )
            return;
        const DDSFormatRow* pRow = DDSFormat::findRow( pImage->_dxgiFormat );
        outState._formatName     = pRow != nullptr ? pRow->_pName : "";
        outState._pTextureID     = _image.getTextureID();
        outState._dataBytes      = pImage->_bytes.size();
        outState._format         = pImage->_dxgiFormat;
        outState._width          = pImage->_width;
        outState._height         = pImage->_height;
        outState._depth          = pImage->_depth;
        outState._layerCount     = pImage->_layerCount;
        outState._mipCount       = pImage->_mipCount;
        outState._mip            = _mip;
        outState._mipWidth       = MathUtil::getMipExtent( pImage->_width, _mip );
        outState._mipHeight      = MathUtil::getMipExtent( pImage->_height, _mip );
        outState._imageWidth     = _imageWidth;
        outState._bUndecodable   = _bUndecodable;
    }

    void TexturePreviewViewModel::setChannel( RenderTargetChannel channel )
    {
        if ( _viewParams._channel == channel )
            return;
        _viewParams._channel = channel;
        _bImageDirty         = SW_TRUE;
    }

    void TexturePreviewViewModel::setMip( uint32 mip )
    {
        const uint32 clamped = MathUtil::min( mip, getLastMip() );
        if ( _mip == clamped )
            return;
        _mip          = clamped;
        _bDecodeDirty = SW_TRUE;
    }

    void TexturePreviewViewModel::releaseTexture()
    {
        _decodeJob.discard();
        _image.release();
        _decodedMip = DecodedTextureMip{};
        _document._pImage.reset();
        _document._contentHash   = 0;
        _document._contentSerial = kUnseenContentSerial;
        _imageWidth              = 0;
        _bDecodeDirty            = SW_FALSE;
        _bImageDirty             = SW_FALSE;
        _bUndecodable            = SW_FALSE;
    }

    uint32 TexturePreviewViewModel::getLastMip() const
    {
        return _document._pImage != nullptr && _document._pImage->_mipCount > 0 ? _document._pImage->_mipCount - 1 : 0u;
    }

    ToolAssetLoadResult TexturePreviewViewModel::readDocument( string_view path, TexturePreviewDocument& outStaged, string& outStatus ) const
    {
        outStaged._importedPath           = TextureImporter::resolveTextureAsset( path );
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( outStaged._importedPath );
        outStaged._diskPath               = diskPath.has_value() ? *diskPath : DiskPath{};
        outStaged._contentSerial          = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
        if ( outStaged._diskPath.empty() || FileUtil::exists( outStaged._diskPath ) == false )
        {
            outStatus = SW_LOCKEY( "EdStatus", "TextureNotImported" );
            return ToolAssetLoadResult::Missing;
        }
        (void)AssetHotReloadSubsystem::updateContentHash( outStaged._diskPath, outStaged._contentHash );
        vector<uint8>            bytes;
        shared_ptr<DDSImageData> pImage = sw::make_shared<DDSImageData>();
        const bool               bRead  = FileUtil::readFile( outStaged._diskPath, bytes ).has_value() && DDSLoader::loadFromMemory( bytes.data(), bytes.size(), *pImage );
        if ( bRead == false || pImage->isValid() == false )
        {
            outStatus = SW_LOCKEY( "EdStatus", "TextureReadFailed" );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged._pImage = std::move( pImage );
        outStatus         = SW_LOCKEY( "EdStatus", "Loaded" );
        return ToolAssetLoadResult::Loaded;
    }

    void TexturePreviewViewModel::applyDocument( string_view path, TexturePreviewDocument&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        if ( _documentPath != path )
        {
            _documentPath = path;
            _mip          = 0;
            _image.release(); // 새 텍스처를 푸는 동안 앞 텍스처를 보이지 않는다. 같은 텍스처를 다시 읽으면 새 이미지가 올 때까지 앞 것을 둔다
        }
        _document     = std::move( staged );
        _mip          = MathUtil::min( _mip, getLastMip() ); // 다시 임포트해 밉이 줄 수 있다
        _bDecodeDirty = SW_TRUE;
    }

    void TexturePreviewViewModel::reloadIfFileChanged()
    {
        if ( _document._diskPath.empty() )
            return;
        const uint64 serial = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
        if ( AssetHotReloadSubsystem::pollContentChange( _document._diskPath, serial, _document._contentSerial, _document._contentHash ) == false )
            return;
        const string path = _documentPath;
        (void)loadDocument( path ); // 읽지 못하면 앞 이미지를 두고 상태 줄이 알린다
    }

    void TexturePreviewViewModel::syncImage()
    {
        if ( _bDecodeDirty != SW_FALSE )
        {
            _bDecodeDirty = SW_FALSE;
            _bUndecodable = SW_FALSE;
            _imageWidth   = 0;
            _decodedMip   = DecodedTextureMip{};
            if ( _document._pImage != nullptr )
            {
                _decodeJob.start<&TexturePreviewViewModel::decodeMip>( "texturePreview.decode", TexturePreviewDecodeInput{ _document._pImage, _mip } );
            }
            else
            {
                _decodeJob.discard();
                _image.release(); // 보일 텍스처가 없다
            }
        }

        TexturePreviewDecodeResult result{};
        const EditorJobPoll        poll = _decodeJob.take( result );
        if ( poll == EditorJobPoll::Ready )
        {
            _decodedMip   = std::move( result._mip );
            _bUndecodable = result._bDecoded ? SW_FALSE : SW_TRUE;
            _bImageDirty  = SW_TRUE;
        }
        EditorRenderViewSubsystem* const pRenderView = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( poll == EditorJobPoll::Running && pRenderView != nullptr )
            pRenderView->requestAnimationFrame(); // 끝난 결과를 받을 프레임이 온다(에디터 유휴로 들지 않는다)

        // 푸는 동안 바꾼 채널은 결과가 올 때 함께 반영된다.
        if ( _bImageDirty != SW_FALSE && poll != EditorJobPoll::Running )
        {
            _bImageDirty = SW_FALSE;
            rebuildImage();
        }
    }

    void TexturePreviewViewModel::rebuildImage()
    {
        RenderTargetPreviewImage preview{};
        if ( RenderTargetViewParams::tryMakePreviewImage( _decodedMip._bytes, _decodedMip._layout, _decodedMip._format, false, _viewParams, preview ) == false )
        {
            _imageWidth = 0;
            _image.release();
            return;
        }
        _imageWidth = preview._width;
        _image.setImage( preview._width, preview._height, std::move( preview._bytes ) );
    }

    optional<TexturePreviewDecodeResult> TexturePreviewViewModel::decodeMip( const TexturePreviewDecodeInput& input, const StopToken& /*stopToken*/ )
    {
        TexturePreviewDecodeResult result{};
        result._bDecoded = DecodedTextureMip::decode( *input._pImage, input._mip, result._mip );
        return result;
    }
} // namespace sw::editor
