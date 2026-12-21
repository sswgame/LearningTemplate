#include "pch.h"

#include "Engine/Visual/2D/Sprite/SpriteClipAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    namespace
    {
        /** @brief 네 칸 중 하나라도 0 보다 크면 true 입니다. */
        bool hasPositiveComponent( const float4& value )
        {
            return value._x > 0.0f || value._y > 0.0f || value._z > 0.0f || value._w > 0.0f;
        }

        /** @brief 네 칸 중 하나라도 음수면 true 입니다. */
        bool hasNegativeComponent( const float4& value )
        {
            return value._x < 0.0f || value._y < 0.0f || value._z < 0.0f || value._w < 0.0f;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool SpriteClipAsset::loadFromAsset( const AssetID& assetID )
    {
        // 빈 id 는 "클립 없음" 이다. 읽기 오류로 알리지 않는다.
        if ( assetID.view().empty() )
        {
            clear();
            return false;
        }
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    bool SpriteClipAsset::loadFromDiskFile( const DiskPath& diskPath )
    {
        if ( diskPath.empty() )
        {
            clear();
            return false;
        }
        return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, *this );
    }

    bool SpriteClipAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( absPath.str().empty() )
            return false;
        return AssetComposer::saveText( absPath, AssetSaveText::makeComplete( toXML() ) ); // 칸을 빼지 않고 쓴다
    }

    bool SpriteClipAsset::loadFromDetachedText( string_view xml )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xml, "<sprite clip text>", *this );
    }

    SpriteClipAsset::SpriteClipAsset() = default;

    void SpriteClipAsset::clear()
    {
        _atlasPath.clear();
        _atlasPixelSize = float2{ 0.0f, 0.0f };
        _listFrame.clear();
        _listKey.clear();
        _listAnimation.clear();
    }

    bool SpriteClipAsset::postLoad( string_view sourceLabel )
    {
        // 음수 크기 · 테두리는 쓸 수 없는 값이다 — 0 으로 바꿔 읽지 않고 오류로 멈춘다.
        bool bValid = true;
        if ( _atlasPixelSize._x < 0.0f || _atlasPixelSize._y < 0.0f )
        {
            SW_LOG_ERROR_ID( "SpriteClip.SpriteClipAtlasPixelSizeMust", "Sprite clip '%#': _atlasPixelSize must not be negative", sourceLabel );
            bValid = false;
        }
        for ( size_t frameIndex = 0; frameIndex < _listFrame.size(); ++frameIndex )
        {
            const SpriteClipFrame& frame = _listFrame[frameIndex];
            if ( frame.usesLibrary() && frame._category.empty() )
            {
                SW_LOG_ERROR_ID( "SpriteClip.SpriteClipLabelNeedsCategory", "Sprite clip '%#' frame %#: _label '%#' needs a _category", sourceLabel, frameIndex, frame._label.c_str() );
                bValid = false;
            }
            if ( hasNegativeComponent( frame._borderPixels ) == false )
                continue;
            SW_LOG_ERROR_ID( "SpriteClip.SpriteClipFrameBorderPixels", "Sprite clip '%#' frame %#: _borderPixels must not be negative", sourceLabel, frameIndex );
            bValid = false;
        }
        for ( const SpriteClipAnimation& animation : _listAnimation )
        {
            if ( animation._loopMode != LoopMode::PingPong )
                continue;
            SW_LOG_ERROR_ID( "SpriteClip.PingPongUnsupported", "Sprite clip '%#': animation '%#' _loopMode PingPong is not supported (use Once or Loop)", sourceLabel, animation._name );
            bValid = false;
        }
        if ( bValid == false )
            return false;

        // 비율 테두리는 파일에 없다 — 픽셀 테두리와 아틀라스 크기로 채운다. 아틀라스 크기가 없으면 그 테두리를 버리고 알린다.
        const uint32 droppedBorderCount = rebuildFrameBorders();
        if ( droppedBorderCount > 0 )
        {
            SW_LOG_ERROR_ID( "SpriteClip.SpriteClipFramePixel", "Sprite clip '%#': %# frame(s) have a pixel border but the clip has no _atlasPixelSize - read without those borders", sourceLabel,
                             droppedBorderCount );
        }

        // 구간은 프레임 목록 안으로 자른다. 잘리거나 버린 것은 로드마다 한 번 알린다(조용히 다른 프레임을 보이지 않게 하려는 것이다).
        // 에디터는 구간 칸을 숫자로 바로 고치므로 프레임을 지운 뒤 저장한 파일에 프레임 밖 구간이 남을 수 있다.
        const int32                 frameCount   = getFrameCount();
        uint32                      clampedCount = 0;
        vector<SpriteClipAnimation> listKept;
        listKept.reserve( _listAnimation.size() );
        for ( SpriteClipAnimation& animation : _listAnimation )
        {
            const int64 requestedFirst = animation._firstFrame;
            const int64 requestedCount = animation._frameCount;
            const int64 firstFrame     = MathUtil::clamp<int64>( requestedFirst, 0, frameCount );
            const int64 lastFrame      = MathUtil::clamp<int64>( requestedFirst + requestedCount, firstFrame, frameCount );
            animation._firstFrame      = static_cast<int32>( firstFrame );
            animation._frameCount      = static_cast<int32>( lastFrame - firstFrame );
            const bool bRangeKept      = ( firstFrame == requestedFirst ) && ( lastFrame - firstFrame == requestedCount );
            if ( bRangeKept == false )
                ++clampedCount;
            // 알림은 이름으로 찾으므로 이름이 빈 알림은 울릴 곳이 없다.
            VectorUtil::removeIf( animation._listNotify, []( const AnimationNotifyEvent& event )
            { return event._name.empty(); } );
            if ( animation._name.empty() || animation._frameCount <= 0 )
                continue;
            listKept.push_back( std::move( animation ) );
        }
        _listAnimation = std::move( listKept );
        // 이름으로 찾으므로(`findAnimation`) 같은 이름의 뒤쪽 구간은 재생할 길이 없다. 에디터는 막으니 손으로 고친 파일에서만 나온다.
        for ( const SpriteClipAnimation& animation : _listAnimation )
        {
            if ( findAnimation( animation._name ) != &animation )
                SW_LOG_WARNING_ID( "SpriteClip.DuplicateAnimationName", "Sprite clip '%#': animation '%#' is listed twice - only the first can play", sourceLabel, animation._name );
        }
        if ( clampedCount > 0 )
        {
            SW_LOG_WARNING_ID( "Animation.SpriteClipRangeClamped", "Sprite clip '%#': %# animation range(s) fell outside the %# frame(s) and were clamped or dropped", sourceLabel, clampedCount,
                               frameCount );
        }
        return true;
    }

    bool SpriteClipFrame::makeBorderFractions( const float4& uvRect, const float4& borderPixels, const float2& atlasPixelSize, float4& outBorder )
    {
        outBorder = float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        if ( hasPositiveComponent( borderPixels ) == false )
            return true;
        // 프레임의 픽셀 크기 = UV 크기 × 아틀라스 크기(폭이 음수인 뒤집힌 프레임도 크기는 절댓값이다).
        const float32 frameWidth  = MathUtil::abs( uvRect._z ) * atlasPixelSize._x;
        const float32 frameHeight = MathUtil::abs( uvRect._w ) * atlasPixelSize._y;
        if ( frameWidth <= 0.0f || frameHeight <= 0.0f )
            return false;
        outBorder._x = MathUtil::saturate( borderPixels._x / frameWidth );
        outBorder._y = MathUtil::saturate( borderPixels._y / frameHeight );
        outBorder._z = MathUtil::saturate( borderPixels._z / frameWidth );
        outBorder._w = MathUtil::saturate( borderPixels._w / frameHeight );
        return true;
    }

    uint32 SpriteClipAsset::rebuildFrameBorders()
    {
        uint32 droppedCount{ 0 };
        for ( SpriteClipFrame& frame : _listFrame )
        {
            if ( SpriteClipFrame::makeBorderFractions( frame._uvRect, frame._borderPixels, _atlasPixelSize, frame._border ) == false )
                ++droppedCount;
        }
        return droppedCount;
    }

    string SpriteClipAsset::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType() );
    }

    bool SpriteClipAsset::usesLibrary() const
    {
        return ContainerUtil::containsIf( _listFrame, []( const SpriteClipFrame& frame )
        { return frame.usesLibrary(); } );
    }

    const SpriteClipFrame* SpriteClipAsset::findFrame( int32 frameIndex ) const
    {
        if ( frameIndex < 0 || frameIndex >= getFrameCount() )
            return nullptr;
        return &_listFrame[static_cast<size_t>( frameIndex )];
    }

    float32 SpriteClipAsset::getFrameDurationSeconds( int32 frameIndex, float32 animatorFrameSeconds ) const
    {
        const SpriteClipFrame* pFrame = findFrame( frameIndex );
        if ( pFrame == nullptr || pFrame->_durationMs <= 0 )
            return animatorFrameSeconds;
        return Duration::fromMilliseconds( pFrame->_durationMs ).toSecondsFloat32();
    }

    const SpriteClipAnimation* SpriteClipAsset::findAnimation( string_view name ) const
    {
        return VectorUtil::findBy<&SpriteClipAnimation::_name>( _listAnimation, name );
    }

    bool SpriteClipAsset::findFrameRange( string_view name, SpriteClipAnimation& outRange ) const
    {
        if ( _listAnimation.empty() )
        {
            if ( _listFrame.empty() )
                return false;
            outRange._firstFrame = 0;
            outRange._frameCount = getFrameCount();
            outRange._loopMode   = LoopMode::Loop;
            return true;
        }
        const SpriteClipAnimation* pAnimation = findAnimation( name );
        if ( pAnimation == nullptr )
            return false;
        outRange._firstFrame = pAnimation->_firstFrame;
        outRange._frameCount = pAnimation->_frameCount;
        outRange._loopMode   = pAnimation->_loopMode;
        return true;
    }

    float32 SpriteClipAsset::computeFrameStartSeconds( int32 frameIndex, float32 animatorFrameSeconds ) const
    {
        const int32 endFrame  = MathUtil::min( frameIndex, getFrameCount() );
        float32     startTime = 0.0f;
        for ( int32 earlierFrame = 0; earlierFrame < endFrame; ++earlierFrame )
        {
            startTime += getFrameDurationSeconds( earlierFrame, animatorFrameSeconds );
        }
        return startTime;
    }

    bool SpriteClipAsset::sampleTransformKey( float32 clipTime, SpriteClipKey& outKey ) const
    {
        if ( _listKey.empty() )
            return false;

        // 앞 키 = 시각이 clipTime 이하인 것 중 가장 늦은 것, 뒤 키 = clipTime 보다 늦은 것 중 가장 이른 것. 순서가 없는 목록이라 한 번 훑는다.
        const SpriteClipKey* pBefore = nullptr;
        const SpriteClipKey* pAfter  = nullptr;
        for ( const SpriteClipKey& key : _listKey )
        {
            if ( key._time <= clipTime )
            {
                if ( pBefore == nullptr || key._time > pBefore->_time )
                    pBefore = &key;
            }
            else if ( pAfter == nullptr || key._time < pAfter->_time )
            {
                pAfter = &key;
            }
        }

        if ( pBefore == nullptr || pAfter == nullptr )
        {
            outKey = ( pBefore != nullptr ) ? *pBefore : *pAfter;
            return true;
        }

        const float32 alpha = ( clipTime - pBefore->_time ) / ( pAfter->_time - pBefore->_time );
        outKey._time        = clipTime;
        outKey._position._x = MathUtil::lerp( pBefore->_position._x, pAfter->_position._x, alpha );
        outKey._position._y = MathUtil::lerp( pBefore->_position._y, pAfter->_position._y, alpha );
        outKey._angle       = Radians::fromRadians( MathUtil::lerp( pBefore->_angle.radians(), pAfter->_angle.radians(), alpha ) );
        return true;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct SpriteClipCacheInternal
        {
            [[nodiscard]] static bool load( const AssetID& assetID, SpriteClipAsset& outClip ) { return outClip.loadFromAsset( assetID ); }
        };
    } // namespace

    SW_SHARED_ASSET_CACHE( SpriteClipAsset, SpriteClipAsset, SpriteClipAsset::kAssetType.withLoader( AssetTypeLoader::with<SpriteClipAsset, &SpriteClipCacheInternal::load>( MemoryTag::Animation ) ) );
} // namespace sw
