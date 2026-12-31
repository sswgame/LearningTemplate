#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/PassOutputViewModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

namespace sw::editor
{
    void PassOutputViewModel::selectPass( const string& passName )
    {
        editor::EditorSubsystem::getSubsystem<RenderTargetRegistrySubsystem>().setCapturedPass( passName );
    }

    void PassOutputViewModel::gather( PassOutputViewState& inoutState )
    {
        RenderTargetRegistrySubsystem& registry = editor::EditorSubsystem::getSubsystem<RenderTargetRegistrySubsystem>();
        syncSources( registry );
        syncReadback( registry );
        syncImages( inoutState._tileWidth );

        inoutState._listPass = _listPass;
        inoutState._passName = _passName;
        inoutState._listTile.clear();
        for ( const Source& source : _listSource )
        {
            const float32 aspect = static_cast<float32>( source._info._width ) / static_cast<float32>( MathUtil::max( source._info._height, 1u ) );
            for ( const TileImage& tileImage : source._listTileImage )
            {
                inoutState._listTile.push_back( PassOutputTile{ tileImage._tile._pName, source._info._name, tileImage._image.getTextureID(), aspect } );
            }
            if ( source._liveImage.getTextureID() != nullptr )
                inoutState._listTile.push_back( PassOutputTile{ source._info._name, source._info._name, source._liveImage.getTextureID(), aspect } );
        }
    }

    void PassOutputViewModel::gatherValues()
    {
        RenderTargetRegistrySubsystem& registry = editor::EditorSubsystem::getSubsystem<RenderTargetRegistrySubsystem>();
        syncSources( registry );
        syncReadback( registry );
    }

    void PassOutputViewModel::release()
    {
        for ( Source& source : _listSource )
        {
            source._liveImage.release();
            for ( TileImage& tileImage : source._listTileImage )
            {
                tileImage._image.release();
            }
        }
        _listSource.clear();
        _generation    = 0;
        _readIndex     = 0;
        _pendingSerial = 0;
    }

    string PassOutputViewModel::findDefaultPass( const vector<RenderTargetInfo>& listTarget, const vector<string>& listPass )
    {
        const RenderTargetInfo* pTarget = VectorUtil::findBy<&RenderTargetInfo::_name>( listTarget, string_view{ GBufferLayout::kAlbedoName } );
        if ( pTarget == nullptr )
            pTarget = VectorUtil::findBy<&RenderTargetInfo::_bPresented>( listTarget, uint8{ SW_TRUE } );
        if ( pTarget == nullptr )
            return listPass.empty() ? string{} : listPass.back();
        const vector<string>& listProducer = pTarget->_listProducer;
        for ( size_t index = listProducer.size(); index > 0; --index )
        {
            if ( VectorUtil::contains( listPass, listProducer[index - 1] ) )
                return listProducer[index - 1];
        }
        return {};
    }

    void PassOutputViewModel::syncSources( RenderTargetRegistrySubsystem& registry )
    {
        const uint64 generation = registry.getGeneration();
        string       wantedPass = registry.getCapturedPass();
        if ( wantedPass.empty() )
            wantedPass = _passName; // 다시 연 창은 마지막에 보던 패스를 잇는다
        if ( generation != _generation || wantedPass != _passName )
        {
            release();
            vector<RenderTargetInfo> listTarget;
            registry.snapshot( listTarget );
            registry.snapshotPasses( _listPass );
            if ( VectorUtil::contains( _listPass, wantedPass ) == false ) // 파이프라인이 바뀌어 없어진 패스
                wantedPass = findDefaultPass( listTarget, _listPass );
            _passName         = wantedPass;
            _generation       = generation;
            string depthLabel = _passName;
            depthLabel += RenderTargetInfo::kDepthProducerSuffix;
            for ( const RenderTargetInfo& target : listTarget )
            {
                const RenderTargetRegistrySubsystem::CaptureName name     = RenderTargetRegistrySubsystem::CaptureName::parse( target._name );
                const bool                                       bCapture = name._pass.empty() == false && name._pass == _passName;
                const bool                                       bDepth   = target._bDepth != SW_FALSE && VectorUtil::contains( target._listProducer, depthLabel );
                if ( bCapture == false && bDepth == false )
                    continue;
                Source source{ target, GBufferTexelDecoder::findAttachment( name._attachment ), EditorViewImageRegistration{ EditorViewImageUse::DebugTarget }, {}, {}, 0 };
                if ( source._pDesc != nullptr )
                {
                    vector<GBufferTile> listTile;
                    GBufferTexelDecoder::collectTiles( *source._pDesc, listTile );
                    for ( const GBufferTile& tile : listTile )
                    {
                        source._listTileImage.push_back( TileImage{ tile, EditorViewCPUImage{ "editor/passoutput" } } );
                    }
                }
                _listSource.push_back( std::move( source ) );
            }
        }
        if ( _passName.empty() == false )
            registry.setCapturedPass( _passName );
    }

    void PassOutputViewModel::syncReadback( RenderTargetRegistrySubsystem& registry )
    {
        if ( _listSource.empty() )
            return;
        if ( _pendingSerial != 0 )
        {
            RenderTargetReadback arrived{};
            const AsyncLoadState state = registry.takeReadback( _pendingSerial, arrived );
            if ( state != AsyncLoadState::Pending )
            {
                _pendingSerial = 0;
                if ( state == AsyncLoadState::Ready && arrived._bSucceeded != SW_FALSE )
                {
                    _listSource[_readIndex]._readback   = std::move( arrived );
                    _listSource[_readIndex]._imageWidth = 0;
                }
                _readIndex = ( _readIndex + 1 ) % _listSource.size();
            }
        }
        // shortcut: 한 점의 값에도 텍스처를 통째로 읽는다. 부분 되읽기가 RHI 에 생기면 픽셀 값은 한 텍셀만 읽는다.
        if ( _pendingSerial == 0 )
        {
            const RenderTargetInfo& info = _listSource[_readIndex]._info;
            if ( RenderTargetReadback::isDecodableFormat( info._format, info._bDepth != SW_FALSE ) )
                _pendingSerial = registry.requestReadback( info._texture, 0 );
            else
                _readIndex = ( _readIndex + 1 ) % _listSource.size();
        }
        const bool bFirstRound = ContainerUtil::containsIf( _listSource, []( const Source& source )
        { return source._readback._bSucceeded == SW_FALSE && RenderTargetReadback::isDecodableFormat( source._info._format, source._info._bDepth != SW_FALSE ); } );
        // 한 바퀴를 채운 뒤에는 다른 까닭으로 그리는 프레임에만 다시 읽는다. 에디터 유휴를 막지 않는다.
        EditorRenderViewSubsystem* const pRenderView = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( bFirstRound && pRenderView != nullptr )
            pRenderView->requestAnimationFrame();
    }

    void PassOutputViewModel::syncImages( uint32 tileWidth )
    {
        for ( Source& source : _listSource )
        {
            const bool bLive = source._pDesc == nullptr && source._info._bDepth == SW_FALSE;
            source._liveImage.sync( bLive ? source._info._texture : RHITextureHandle{} );
            const bool bRebuild = source._readback._bSucceeded != SW_FALSE && source._imageWidth != tileWidth;
            if ( bRebuild )
            {
                SW_EDITOR_PROFILE_SCOPE( "renderTargets.passOutputTiles" );
                source._imageWidth = tileWidth;
            }
            for ( TileImage& tileImage : source._listTileImage )
            {
                RenderTargetViewParams::PreviewImage image{};
                if ( bRebuild && GBufferTexelDecoder::tryMakeTileImage( source._readback, source._info._format, tileImage._tile, tileWidth, image ) )
                    tileImage._image.setImage( image._width, image._height, std::move( image._bytes ) );
                tileImage._image.sync();
            }
        }
    }

    bool PassOutputViewModel::readValues( const float2& uv, vector<PassOutputValue>& outListValue ) const
    {
        outListValue.clear();
        vector<GBufferDecodedValue> listDecoded;
        for ( const Source& source : _listSource )
        {
            const RHITextureMipSpan& layout = source._readback._layout;
            const bool               bDepth = source._info._bDepth != SW_FALSE;
            int2                     texel{};
            float4                   value{};
            const bool               bInside = source._readback._bSucceeded != SW_FALSE && RenderTargetViewParams::mapPreviewToTexel( uv, float2{ 1.0f, 1.0f }, layout._width, layout._height, texel );
            if ( bInside == false )
                continue;
            if ( RenderTargetReadback::readPixel( source._readback._bytes, layout, source._info._format, bDepth, static_cast<uint32>( texel._x ), static_cast<uint32>( texel._y ), value ) == false )
                continue;
            if ( source._pDesc == nullptr )
            {
                if ( RenderTargetRegistrySubsystem::CaptureName::parse( source._info._name )._attachment == RenderTargetRegistrySubsystem::CaptureName::kStencil )
                    value._x = MathUtil::round( value._x * static_cast<float32>( std::numeric_limits<uint8>::max() ) ); // 스텐실에 적은 정수로 보인다
                outListValue.push_back( PassOutputValue{ source._info._name, value, RenderTargetReadback::getChannelCount( source._info._format, bDepth ) } );
                continue;
            }
            GBufferTexelDecoder::decodeTexel( *source._pDesc, value, listDecoded );
            for ( const GBufferDecodedValue& decoded : listDecoded )
            {
                outListValue.push_back( PassOutputValue{
                    decoded._pName, float4{ decoded._value._x, decoded._value._y, decoded._value._z, 0.0f },
                    decoded._componentCount
                } );
            }
        }
        return outListValue.empty() == false;
    }
} // namespace sw::editor
