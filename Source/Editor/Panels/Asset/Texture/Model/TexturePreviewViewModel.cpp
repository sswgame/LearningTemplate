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
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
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
        , _readJob{}
        , _decodeJob{}
        , _mip{ 0 }
        , _imageWidth{ 0 }
        , _bReloading{ SW_FALSE }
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

    bool TexturePreviewViewModel::prepareRead( string_view path, EditorDocumentPreparedRead& outPrepared )
    {
        if ( path.empty() )
            return true;
        const PreparedRead* const pRead = _readJob.prepare<&TexturePreviewViewModel::readInBackground>( "texturePreview.read", ReadRequest{ string{ path }, EditorPaths::resolveWritePath( path ), makeDocument( path ) } );
        if ( pRead == nullptr )
            return false;
        outPrepared._baseline = pRead->_baseline;
        return true;
    }

    void TexturePreviewViewModel::gather( State& outState )
    {
        reloadIfFileChanged();
        syncImage();
        _image.sync();

        outState                   = State{};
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
        _readJob.discard();
        _decodeJob.discard();
        _image.release();
        _decodedMip = DecodedTextureMip{};
        _document._pImage.reset();
        _document._contentHash   = 0;
        _document._contentSerial = kUnseenContentSerial;
        _imageWidth              = 0;
        _bReloading              = SW_FALSE;
        _bDecodeDirty            = SW_FALSE;
        _bImageDirty             = SW_FALSE;
        _bUndecodable            = SW_FALSE;
    }

    uint32 TexturePreviewViewModel::getLastMip() const
    {
        return _document._pImage != nullptr && _document._pImage->_mipCount > 0 ? _document._pImage->_mipCount - 1 : 0u;
    }

    expected<ReadResult, string> TexturePreviewViewModel::readDocument( string_view path, TexturePreviewDocument& outStaged, string& outStatus ) const
    {
        // 워커가 읽어 둔 것이 없으면(Reload 단추) 지금 읽는다.
        ReadResult             result   = ReadResult::Invalid;
        optional<PreparedRead> prepared = _readJob.take( path );
        if ( prepared.has_value() )
        {
            outStaged = std::move( prepared->_document );
            result    = prepared->_result;
        }
        else
        {
            outStaged = makeDocument( path );
            result    = readTexture( outStaged );
        }
        if ( result == ReadResult::Invalid )
            return unexpected( SW_LOCKEY( "EdStatus", "TextureReadFailed" ) );
        outStatus = result == ReadResult::Missing ? SW_LOCKEY( "EdStatus", "TextureNotImported" ) : SW_LOCKEY( "EdStatus", "Loaded" );
        return result;
    }

    TexturePreviewDocument TexturePreviewViewModel::makeDocument( string_view path )
    {
        TexturePreviewDocument document{};
        document._importedPath            = TextureImporter::resolveTextureAsset( path );
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( document._importedPath );
        document._diskPath                = diskPath.has_value() ? *diskPath : DiskPath{};
        document._contentSerial           = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
        return document;
    }

    ReadResult TexturePreviewViewModel::readTexture( TexturePreviewDocument& inoutDocument )
    {
        if ( inoutDocument._diskPath.empty() || FileUtil::exists( inoutDocument._diskPath ) == false )
            return ReadResult::Missing;
        (void)AssetHotReloadSubsystem::updateContentHash( inoutDocument._diskPath, inoutDocument._contentHash );
        vector<uint8>            bytes;
        shared_ptr<DDSImageData> pImage = sw::make_shared<DDSImageData>();
        const bool               bRead  = FileUtil::readFile( inoutDocument._diskPath, bytes ).has_value() && DDSLoader::loadFromMemory( bytes.data(), bytes.size(), *pImage );
        if ( bRead == false || pImage->isValid() == false )
            return ReadResult::Invalid;
        inoutDocument._pImage = std::move( pImage );
        return ReadResult::Read;
    }

    optional<TexturePreviewViewModel::PreparedRead> TexturePreviewViewModel::readInBackground( const ReadRequest& request, const StopToken& /*stopToken*/ )
    {
        PreparedRead read{};
        read._path = request._path;
        if ( request._sourcePath.has_value() )
            read._baseline.emplace( *request._sourcePath ); // 읽기 앞에 잰다(`AssetReadBaseline`)
        read._document = request._document;
        read._result   = readTexture( read._document );
        return read;
    }

    void TexturePreviewViewModel::requestNextFrame()
    {
        EditorRenderViewSubsystem* const pRenderView = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>(); // 셸 없는 테스트에는 없다
        if ( pRenderView != nullptr )
            pRenderView->requestAnimationFrame();
    }

    void TexturePreviewViewModel::applyDocument( string_view path, TexturePreviewDocument&& staged, ReadResult /*result*/ ) noexcept
    {
        if ( _documentPath != path )
        {
            _documentPath = path;
            _mip          = 0;
            _image.release(); // 새 텍스처를 푸는 동안 앞 텍스처를 보이지 않는다. 같은 텍스처를 다시 읽으면 새 이미지가 올 때까지 앞 것을 둔다
        }
        _document     = std::move( staged );
        _bReloading   = SW_FALSE;
        _mip          = MathUtil::min( _mip, getLastMip() ); // 다시 임포트해 밉이 줄 수 있다
        _bDecodeDirty = SW_TRUE;
    }

    void TexturePreviewViewModel::reloadIfFileChanged()
    {
        if ( _bReloading == SW_FALSE )
        {
            if ( _document._diskPath.empty() )
                return;
            const uint64 serial = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
            if ( _document._contentSerial == kUnseenContentSerial )
                _document._contentSerial = serial; // 놓은 문서는 견줄 내용이 없다 — 게임 스레드에서 파일을 해시하지 않고 바로 읽힌다
            else if ( AssetHotReloadSubsystem::pollContentChange( _document._diskPath, serial, _document._contentSerial, _document._contentHash ) == false )
                return;
            _bReloading = SW_TRUE;
        }
        EditorDocumentPreparedRead prepared{}; // 쓰지 않는다 — 이 창은 저장하지 않아 디스크 기준이 필요 없다
        if ( prepareRead( _documentPath, prepared ) == false )
        {
            requestNextFrame();
            return;
        }
        _bReloading       = SW_FALSE;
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
                _decodeJob.start<&TexturePreviewViewModel::decodeMip>( "texturePreview.decode", DecodeInput{ _document._pImage, _mip } );
            }
            else
            {
                _decodeJob.discard();
                _image.release(); // 보일 텍스처가 없다
            }
        }

        DecodeResult         result{};
        const AsyncLoadState poll = _decodeJob.take( result );
        if ( poll == AsyncLoadState::Ready )
        {
            _decodedMip   = std::move( result._mip );
            _bUndecodable = result._bDecoded ? SW_FALSE : SW_TRUE;
            _bImageDirty  = SW_TRUE;
        }
        if ( poll == AsyncLoadState::Pending )
            requestNextFrame();

        // 푸는 동안 바꾼 채널은 결과가 올 때 함께 반영된다.
        if ( _bImageDirty != SW_FALSE && poll != AsyncLoadState::Pending )
        {
            _bImageDirty = SW_FALSE;
            rebuildImage();
        }
    }

    void TexturePreviewViewModel::rebuildImage()
    {
        RenderTargetViewParams::PreviewImage preview{};
        if ( RenderTargetViewParams::tryMakePreviewImage( _decodedMip._bytes, _decodedMip._layout, _decodedMip._format, false, _viewParams, preview ) == false )
        {
            _imageWidth = 0;
            _image.release();
            return;
        }
        _imageWidth = preview._width;
        _image.setImage( preview._width, preview._height, std::move( preview._bytes ) );
    }

    optional<TexturePreviewViewModel::DecodeResult> TexturePreviewViewModel::decodeMip( const DecodeInput& input, const StopToken& /*stopToken*/ )
    {
        optional<DecodeResult> result{ std::in_place };
        result->_bDecoded = DecodedTextureMip::decode( *input._pImage, input._mip, result->_mip );
        return result;
    }
} // namespace sw::editor
