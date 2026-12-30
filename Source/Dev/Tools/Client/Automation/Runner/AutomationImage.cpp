#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"

namespace sw
{
    namespace
    {
        struct AutomationImageInternal
        {
            static constexpr uint32 kExpectedMaxValue = 255; ///< 8 비트 채널의 PPM 만 받는다

            /** @brief PPM 헤더의 다음 수를 읽습니다(공백과 `#` 주석은 건너뜁니다). */
            [[nodiscard]] static bool readHeaderNumber( const uint8* pData, size_t size, size_t& inoutCursor, uint32& outValue )
            {
                while ( inoutCursor < size )
                {
                    const uint8 character   = pData[inoutCursor];
                    const bool  bWhitespace = character == ' ' || character == '\t' || character == '\r' || character == '\n';
                    if ( character == '#' )
                    {
                        while ( inoutCursor < size && pData[inoutCursor] != '\n' )
                        {
                            ++inoutCursor;
                        }
                    }
                    else if ( bWhitespace )
                    {
                        ++inoutCursor;
                    }
                    else
                    {
                        break;
                    }
                }
                constexpr uint64  kMaxHeaderNumber = 999999999;
                const string_view text( reinterpret_cast<const char*>( pData ) + inoutCursor, size - inoutCursor );
                uint64            value{ 0 };
                string_view       rest;
                if ( StringUtil::parseDecimalPrefix( text, value, rest, kMaxHeaderNumber ) == false )
                    return false;
                inoutCursor += text.size() - rest.size();
                outValue = static_cast<uint32>( value );
                return true;
            }

            /** @brief PPM 헤더가 정한 화소 자리입니다(`_offset` 부터 `_pixelBytes` 바이트). */
            struct PpmLayout
            {
                uint32 _width{ 0 };
                uint32 _height{ 0 };
                size_t _offset{ 0 };
                size_t _pixelBytes{ 0 };
            };

            [[nodiscard]] static expected<PpmLayout> readLayout( const uint8* pData, size_t size )
            {
                PpmLayout  layout;
                size_t     cursor       = 2;
                uint32     maxValue     = 0;
                const bool bNotPpmMagic = pData == nullptr || size < 2 || pData[0] != 'P' || pData[1] != '6';
                if ( bNotPpmMagic )
                    return unexpected( Error{ Error::Type::InvalidArgument, "not a binary PPM (P6)" } );
                const bool bBrokenPpmHeader = readHeaderNumber( pData, size, cursor, layout._width ) == false || readHeaderNumber( pData, size, cursor, layout._height ) == false ||
                                              readHeaderNumber( pData, size, cursor, maxValue ) == false || layout._width == 0 || layout._height == 0 || maxValue != kExpectedMaxValue || cursor >= size;
                if ( bBrokenPpmHeader )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the PPM header is broken (needs width height 255)" } );
                // 헤더 끝의 공백 하나 — 공백이 아니면(`255X`) 그 바이트를 화소로 읽어야 할지 알 수 없다.
                const uint8 terminator  = pData[cursor];
                const bool  bWhitespace = terminator == ' ' || terminator == '\t' || terminator == '\r' || terminator == '\n';
                if ( bWhitespace == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the PPM header is broken (needs width height 255)" } );
                ++cursor;
                const uint64 pixelBytes = static_cast<uint64>( layout._width ) * layout._height * 3u;
                if ( size - cursor < pixelBytes )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the PPM is shorter than its header says" } );
                layout._offset     = cursor;
                layout._pixelBytes = static_cast<size_t>( pixelBytes );
                return layout;
            }
        };
    } // namespace

    expected<AutomationImage> AutomationImage::loadPpm( const AbsolutePath& path )
    {
        vector<uint8> bytes;
        if ( FileUtil::readFile( path, bytes ).has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "could not read the image file", path.str() } );
        const expected<AutomationImageInternal::PpmLayout> layout = AutomationImageInternal::readLayout( bytes.data(), bytes.size() );
        if ( layout.has_value() == false )
            return unexpected( layout.error() );
        // 읽은 버퍼를 그대로 화소 칸으로 넘긴다 — 사진 하나(수 MB)를 두 벌 들지 않는다.
        bytes.erase( bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>( layout->_offset ) );
        bytes.resize( layout->_pixelBytes );
        expected<AutomationImage> image{ std::in_place };
        image->_width   = layout->_width;
        image->_height  = layout->_height;
        image->_listRGB = std::move( bytes );
        return image;
    }

    expected<AutomationImage> AutomationImage::parsePpm( const uint8* pData, size_t size )
    {
        const expected<AutomationImageInternal::PpmLayout> layout = AutomationImageInternal::readLayout( pData, size );
        if ( layout.has_value() == false )
            return unexpected( layout.error() );
        expected<AutomationImage> image{ std::in_place };
        image->_width  = layout->_width;
        image->_height = layout->_height;
        image->_listRGB.assign( pData + layout->_offset, pData + layout->_offset + layout->_pixelBytes );
        return image;
    }

    bool AutomationImage::tryParseRegion( string_view text, AutomationImageRegion& outRegion )
    {
        const vector<string_view> listPart = StringUtil::split( text, ",", StringUtil::kSplitDropEmpty );
        if ( listPart.size() != 4 )
            return false;
        float32 arrValue[4]{};
        for ( size_t index = 0; index < 4; ++index )
        {
            const bool bInvalidRectComponent = StringUtil::parseFloat( StringUtil::trim( listPart[index] ), arrValue[index] ) == false || arrValue[index] < 0.0f || arrValue[index] > 1.0f;
            if ( bInvalidRectComponent )
                return false;
        }
        if ( arrValue[0] >= arrValue[2] || arrValue[1] >= arrValue[3] )
            return false;
        outRegion = AutomationImageRegion{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
        return true;
    }

    void AutomationImage::encodePpm( const AutomationImage& image, vector<uint8>& outBytes )
    {
        StringBuilder<constant::buffer::kMax256> headerBuilder;
        headerBuilder.appendFormat( "P6\n%# %#\n255\n", image._width, image._height );
        const string header = headerBuilder.toString();
        outBytes.assign( header.begin(), header.end() );
        outBytes.insert( outBytes.end(), image._listRGB.begin(), image._listRGB.end() );
    }

    AutomationImage AutomationImage::unrotate( const AutomationImage& physical, RHISurfaceTransform transform )
    {
        RHISurfaceRotation rotation{
            transform, RHILogicalExtent{ physical._width, physical._height }
        };
        if ( rotation.isAxisSwapped() )
            rotation._logicalExtent = RHILogicalExtent{ physical._height, physical._width };
        AutomationImage logical;
        logical._width  = rotation._logicalExtent._width;
        logical._height = rotation._logicalExtent._height;
        logical._listRGB.resize( physical._listRGB.size() );
        for ( uint32 y = 0; y < logical._height; ++y )
        {
            for ( uint32 x = 0; x < logical._width; ++x )
            {
                const RHIPhysicalRect source  = rotation.mapLogicalRect( RHILogicalRect{ x, y, 1, 1 } );
                const size_t          fromRGB = ( static_cast<size_t>( source._y ) * physical._width + source._x ) * 3u;
                const size_t          toRGB   = ( static_cast<size_t>( y ) * logical._width + x ) * 3u;
                std::copy_n( physical._listRGB.begin() + static_cast<ptrdiff_t>( fromRGB ), 3, logical._listRGB.begin() + static_cast<ptrdiff_t>( toRGB ) );
            }
        }
        return logical;
    }

    expected<AutomationImage> AutomationImage::reduce( const AutomationImage& image, const AutomationImageRegion& region, uint32 maxWidth )
    {
        const uint32 x0 = static_cast<uint32>( region._x0 * static_cast<float32>( image._width ) );
        const uint32 y0 = static_cast<uint32>( region._y0 * static_cast<float32>( image._height ) );
        const uint32 x1 = MathUtil::min( image._width, MathUtil::roundToInt<uint32>( region._x1 * static_cast<float32>( image._width ) ) );
        const uint32 y1 = MathUtil::min( image._height, MathUtil::roundToInt<uint32>( region._y1 * static_cast<float32>( image._height ) ) );
        if ( x1 <= x0 || y1 <= y0 )
        {
            StringBuilder<constant::buffer::kMax256> sizeBuilder;
            sizeBuilder.appendFormat( "%#x%#", image._width, image._height );
            return unexpected( Error{ Error::Type::InvalidArgument, "the region covers no pixel of the image", sizeBuilder.view() } );
        }
        const uint32              sourceWidth  = x1 - x0;
        const uint32              sourceHeight = y1 - y0;
        const uint32              width        = MathUtil::min( sourceWidth, MathUtil::max( 1u, maxWidth ) );
        const uint32              height       = MathUtil::max( 1u, static_cast<uint32>( static_cast<uint64>( sourceHeight ) * width / sourceWidth ) );
        expected<AutomationImage> reduced{ std::in_place };
        reduced->_width  = width;
        reduced->_height = height;
        reduced->_listRGB.assign( static_cast<size_t>( width ) * height * 3u, 0 );
        for ( uint32 y = 0; y < height; ++y )
        {
            const uint32 sy0 = y0 + static_cast<uint32>( static_cast<uint64>( y ) * sourceHeight / height );
            const uint32 sy1 = MathUtil::max( sy0 + 1, y0 + static_cast<uint32>( static_cast<uint64>( y + 1 ) * sourceHeight / height ) );
            for ( uint32 x = 0; x < width; ++x )
            {
                const uint32 sx0       = x0 + static_cast<uint32>( static_cast<uint64>( x ) * sourceWidth / width );
                const uint32 sx1       = MathUtil::max( sx0 + 1, x0 + static_cast<uint32>( static_cast<uint64>( x + 1 ) * sourceWidth / width ) );
                uint64       arrSum[3] = { 0, 0, 0 };
                for ( uint32 sy = sy0; sy < sy1; ++sy )
                {
                    for ( uint32 sx = sx0; sx < sx1; ++sx )
                    {
                        const uint8* pPixel = &image._listRGB[( static_cast<size_t>( sy ) * image._width + sx ) * 3u];
                        arrSum[0] += pPixel[0];
                        arrSum[1] += pPixel[1];
                        arrSum[2] += pPixel[2];
                    }
                }
                const uint64 count = static_cast<uint64>( sy1 - sy0 ) * ( sx1 - sx0 );
                uint8*       pOut  = &reduced->_listRGB[( static_cast<size_t>( y ) * width + x ) * 3u];
                for ( uint32 channel = 0; channel < 3; ++channel )
                {
                    pOut[channel] = static_cast<uint8>( ( arrSum[channel] + count / 2 ) / count );
                }
            }
        }
        return reduced;
    }

    expected<AutomationImageDifference> AutomationImage::compare( const AutomationImage& actual, const AutomationImage& golden, const AutomationImageThreshold& measure )
    {
        if ( actual._width != golden._width || actual._height != golden._height )
        {
            StringBuilder<constant::buffer::kMax256> sizeBuilder;
            sizeBuilder.appendFormat( "image %#x%#, golden %#x%#", actual._width, actual._height, golden._width, golden._height );
            return unexpected( Error{ Error::Type::InvalidArgument, "the image and the golden differ in size (region or window size changed - record the golden again)", sizeBuilder.view() } );
        }
        const size_t  pixelCount     = static_cast<size_t>( actual._width ) * actual._height;
        size_t        differingCount = 0;
        uint64        distanceSum    = 0;
        vector<uint8> listDeep( pixelCount, 0 ); // 1 = 아직 덩어리에 세지 않은 깊은 화소
        for ( size_t pixel = 0; pixel < pixelCount; ++pixel )
        {
            const uint8* pA       = &actual._listRGB[pixel * 3u];
            const uint8* pB       = &golden._listRGB[pixel * 3u];
            const uint32 distance = static_cast<uint32>( MathUtil::abs( pA[0] - pB[0] ) + MathUtil::abs( pA[1] - pB[1] ) + MathUtil::abs( pA[2] - pB[2] ) );
            distanceSum += distance;
            if ( distance >= measure._differingMinDistance )
                ++differingCount;
            listDeep[pixel] = distance >= measure._deepMinDistance ? 1u : 0u;
        }
        // 깊은 화소의 4 이웃 덩어리 중 가장 큰 것 — 골든은 가로 160 이하라 스택 하나로 훑는다(재귀하지 않는다).
        uint32         largestRegion = 0;
        vector<size_t> listStack;
        const auto     pushDeep = [&]( size_t pixel )
        {
            if ( listDeep[pixel] == 0 )
                return;
            listDeep[pixel] = 0;
            listStack.push_back( pixel );
        };
        for ( size_t seed = 0; seed < pixelCount; ++seed )
        {
            if ( listDeep[seed] == 0 )
                continue;
            pushDeep( seed );
            uint32 regionPixels = 0;
            while ( listStack.empty() == false )
            {
                const size_t pixel = listStack.back();
                listStack.pop_back();
                ++regionPixels;
                const size_t x = pixel % actual._width;
                const size_t y = pixel / actual._width;
                if ( x > 0 )
                    pushDeep( pixel - 1 );
                if ( x + 1 < actual._width )
                    pushDeep( pixel + 1 );
                if ( y > 0 )
                    pushDeep( pixel - actual._width );
                if ( y + 1 < actual._height )
                    pushDeep( pixel + actual._width );
            }
            largestRegion = MathUtil::max( largestRegion, regionPixels );
        }
        expected<AutomationImageDifference> difference{ std::in_place };
        difference->_differingFraction       = pixelCount > 0 ? static_cast<float64>( differingCount ) / static_cast<float64>( pixelCount ) : 0.0;
        difference->_meanDistance            = pixelCount > 0 ? static_cast<float64>( distanceSum ) / ( static_cast<float64>( pixelCount ) * static_cast<float64>( kMaxColorDistance ) ) : 0.0;
        difference->_largestDeepRegionPixels = largestRegion;
        return difference;
    }

} // namespace sw
