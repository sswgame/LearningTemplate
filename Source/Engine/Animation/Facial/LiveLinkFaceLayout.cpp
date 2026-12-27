#include "pch.h"

#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct LiveLinkFaceLayoutInternal
        {
            static constexpr uint32 kPacketFrameRate = 60u; ///< Live Link Face 패킷 머리의 프레임 속도 분자

            /** @brief 받는 채널 값의 범위입니다. 블렌드 셰이프는 0..1, 머리 · 눈 회전은 -1..1 이고 앱이 조금 넘게 보낼 수 있다. 망에서 온 값이라 밖은 자른다. */
            static constexpr float32 kMinChannelValue = -1.0f;
            static constexpr float32 kMaxChannelValue = 2.0f;

            /** @brief Live Link Face 패킷(빅 엔디언)을 읽습니다. 범위 검사 · 끈적한 실패는 `ByteReader` 가 맡고 여기는 FString 꼴만 더한다. */
            class Reader
            {
            public:
                Reader( const uint8* pData, size_t size )
                    : _reader{ pData, size }
                {
                }

                uint8   readUint8() { return _reader.readUint8(); }
                int32   readInt32() { return static_cast<int32>( _reader.readUint32<ByteOrder::Big>() ); }
                float32 readFloat32() { return _reader.readFloat32<ByteOrder::Big>(); }

                /** @brief FString — int32 길이(끝 널 포함) 뒤 ANSI 바이트입니다. 음수 길이(UTF-16)는 받지 않습니다. 실패는 `hasFailed` 가 알리고 빈 글을 냅니다. */
                string readString()
                {
                    const int32 length = readInt32();
                    if ( length < 0 ) // 음수 길이는 UTF-16 문자열이다
                        _reader.markFailed();
                    const uint8* pText = length < 0 ? nullptr : _reader.readView( static_cast<size_t>( length ) );
                    if ( hasFailed() || pText == nullptr )
                        return string{};
                    const bool   bNullTerminated = length > 0 && pText[static_cast<size_t>( length ) - 1] == 0;
                    const size_t textLength      = bNullTerminated ? static_cast<size_t>( length ) - 1 : static_cast<size_t>( length );
                    return string( reinterpret_cast<const utf8*>( pText ), textLength );
                }

                /** @brief 쓰지 않는 필드 @p count 바이트를 건너뜁니다. 모자라면 실패를 기억합니다. */
                void skipBytes( size_t count ) { (void)_reader.skipBytes( count ); }

                bool   hasFailed() const { return _reader.hasFailed(); }
                size_t getRemaining() const { return _reader.getRemainingByteCount(); }

            private:
                ByteReader _reader;
            };
            /** @brief 채널 이름 → 첫 번호 표입니다(같은 이름이 겹치면 앞의 것). 채널마다 선형 찾기를 하지 않고 한 번 짓는다. */
            static unordered_map<hashed_string, uint32> makeChannelIndexMap( const LiveLinkFaceLayout& layout )
            {
                unordered_map<hashed_string, uint32> mapChannelIndex;
                mapChannelIndex.reserve( layout._listChannel.size() );
                for ( size_t channelIndex = 0; channelIndex < layout._listChannel.size(); ++channelIndex )
                {
                    mapChannelIndex.emplace( layout._listChannel[channelIndex], static_cast<uint32>( channelIndex ) );
                }
                return mapChannelIndex;
            }
            /** @brief 길이(끝 0 포함) 앞붙임 문자열을 덧붙입니다. */
            static void appendString( vector<uint8>& outBytes, const string& text )
            {
                ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, static_cast<uint32>( text.size() + 1 ) );
                outBytes.insert( outBytes.end(), text.begin(), text.end() );
                outBytes.push_back( 0 );
            }
        };
    } // namespace

    LiveLinkFaceSource::LiveLinkFaceSource()
        : _listExpression{}
        , _mapExpressionIndex{}
        , _channelCount{ 0 }
        , _generation{ 0 }
        , _bHasFrame{ SW_FALSE }
    {
    }

    void LiveLinkFaceLayout::validate( ValidationContext& context ) const
    {
        unordered_set<hashed_string> uniqueSeen;
        uniqueSeen.reserve( _listChannel.size() );
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( _listChannel[channelIndex].empty() || uniqueSeen.insert( _listChannel[channelIndex] ).second == false )
            {
                context.addError( "LiveLinkFace.LiveLinkFaceLayout", "channel %# needs a unique, non-empty name", channelIndex );
                return;
            }
        }
        if ( _listChannel.empty() )
        {
            context.addError( "LiveLinkFace.LiveLinkFaceLayout2", "Live Link Face layout has no channels" );
            return;
        }
    }

    optional<uint32> LiveLinkFaceLayout::findChannelIndex( const hashed_string& channel ) const
    {
        return VectorUtil::findIndex<uint32>( _listChannel, channel );
    }

    bool LiveLinkFaceMapping::postLoad( string_view sourceLabel )
    {
        // 배치 표는 데이터가 고른다 — 적지 않았으면 기본 표로 물러서지 않고 오류다.
        if ( _layoutPath.empty() )
        {
            SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFaceMapping", "Live Link Face mapping '%#' needs _layoutPath (the packet layout it reads)", sourceLabel );
            return false;
        }
        if ( _layout.loadFromAsset( _layoutPath.getAssetID() ) == false )
            return false; // 읽기가 까닭을 알렸다
        const unordered_map<hashed_string, uint32> mapChannelIndex = LiveLinkFaceLayoutInternal::makeChannelIndexMap( _layout );
        unordered_set<hashed_string>               uniqueSeen;
        for ( const LiveLinkFaceExpression& expression : _listExpression )
        {
            const bool bBadExpression = expression._expression.empty() || expression._listChannel.empty() || uniqueSeen.insert( expression._expression ).second == false;
            if ( bBadExpression )
            {
                SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFaceMapping2", "Live Link Face mapping '%#': expression '%#' needs a unique name and at least one channel", sourceLabel, expression._expression.c_str() );
                return false;
            }
            for ( const LiveLinkFaceChannelWeight& channel : expression._listChannel )
            {
                if ( mapChannelIndex.find( channel._channel ) == mapChannelIndex.end() )
                {
                    SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFaceMapping3", "Live Link Face mapping '%#': expression '%#' names channel '%#' that the packet layout does not have", sourceLabel,
                                     expression._expression.c_str(), channel._channel.c_str() );
                    return false;
                }
            }
        }
        return true;
    }

    expected<LiveLinkFaceFrame> LiveLinkFaceFrame::parse( const uint8* pData, size_t size, const LiveLinkFaceLayout& layout )
    {
        if ( pData == nullptr )
            return unexpected( Error{ ErrorType::InvalidArgument, "empty packet" } );
        LiveLinkFaceFrame                  frame{};
        LiveLinkFaceLayoutInternal::Reader reader( pData, size );
        const uint8                        version = reader.readUint8();
        utf8                               arrDetail[constant::buffer::kMax64]{};
        if ( reader.hasFailed() == false && static_cast<int32>( version ) != layout._packetVersion )
        {
            formatTruncated( arrDetail, constant::buffer::kMax64, "packet %#, layout %#", static_cast<uint32>( version ), layout._packetVersion );
            return unexpected( Error{ ErrorType::InvalidArgument, "packet version differs from the layout", arrDetail } );
        }
        frame._deviceID    = reader.readString();
        frame._subjectName = reader.readString();
        frame._frameNumber = reader.readInt32();
        reader.skipBytes( sizeof( float32 ) + 2 * sizeof( int32 ) ); // 서브프레임 · 프레임 속도(분자 · 분모) — 얼굴 값만 쓴다
        const uint8 channelCount = reader.readUint8();
        if ( reader.hasFailed() == false && channelCount != layout._listChannel.size() )
        {
            formatTruncated( arrDetail, constant::buffer::kMax64, "packet %#, layout %#", static_cast<uint32>( channelCount ), static_cast<uint32>( layout._listChannel.size() ) );
            return unexpected( Error{ ErrorType::InvalidArgument, "packet channel count differs from the layout", arrDetail } );
        }
        frame._listValue.resize( channelCount );
        bool bAllFinite = true;
        for ( float32& value : frame._listValue )
        {
            const float32 raw = reader.readFloat32();
            bAllFinite        = bAllFinite && MathUtil::isFinite( raw );
            // NOLINTNEXTLINE(readability-suspicious-call-argument): 차례가 맞다 — (값, 아래 끝, 위 끝)이다. 상수 이름 끝의 `Value` 가 첫 인자 이름과 닮았을 뿐이다
            value = MathUtil::clamp( raw, LiveLinkFaceLayoutInternal::kMinChannelValue, LiveLinkFaceLayoutInternal::kMaxChannelValue );
        }
        if ( bAllFinite == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "packet has a non-finite channel value" } );
        if ( reader.hasFailed() )
            return unexpected( Error{ ErrorType::InvalidArgument, "packet is shorter than its fields" } );
        if ( reader.getRemaining() != 0 )
        {
            formatTruncated( arrDetail, constant::buffer::kMax64, "%# bytes", static_cast<uint64>( reader.getRemaining() ) );
            return unexpected( Error{ ErrorType::InvalidArgument, "packet has bytes past its last channel", arrDetail } );
        }
        return frame;
    }

    void LiveLinkFaceFrame::write( const LiveLinkFaceFrame& frame, uint8 version, vector<uint8>& outBytes )
    {
        outBytes.clear();
        using Internal = LiveLinkFaceLayoutInternal;
        outBytes.push_back( version );
        Internal::appendString( outBytes, frame._deviceID );
        Internal::appendString( outBytes, frame._subjectName );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, static_cast<uint32>( frame._frameNumber ) );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, BitUtil::floatToBits( 0.0f ) );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, LiveLinkFaceLayoutInternal::kPacketFrameRate );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, 1u );
        outBytes.push_back( static_cast<uint8>( frame._listValue.size() ) );
        for ( const float32 value : frame._listValue )
        {
            ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, BitUtil::floatToBits( value ) );
        }
    }

    void LiveLinkFaceSource::initialize( const LiveLinkFaceLayout& layout, const LiveLinkFaceMapping& mapping )
    {
        _listExpression.clear();
        _mapExpressionIndex.clear();
        _channelCount = static_cast<uint32>( layout._listChannel.size() );
        _bHasFrame    = SW_FALSE;
        ++_generation;
        const unordered_map<hashed_string, uint32> mapChannelIndex = LiveLinkFaceLayoutInternal::makeChannelIndexMap( layout );
        for ( const LiveLinkFaceExpression& expression : mapping._listExpression )
        {
            ExpressionInput input{};
            input._expression = expression._expression;
            for ( const LiveLinkFaceChannelWeight& channel : expression._listChannel )
            {
                // 읽기(`LiveLinkFaceMapping::postLoad`)가 같은 배치로 이미 걸렀다 — 다른 배치와 짝지어 넘기면 그 채널은 알리고 뺀다.
                const auto channelIt = mapChannelIndex.find( channel._channel );
                if ( channelIt == mapChannelIndex.end() )
                {
                    SW_LOG_ERROR_ID( "LiveLinkFace.SourceChannelNotInLayout", "Live Link Face source: expression '%#' names channel '%#' that the packet layout does not have - it is skipped",
                                     expression._expression.c_str(), channel._channel.c_str() );
                    continue;
                }
                input._listChannelIndex.push_back( channelIt->second );
                input._listScale.push_back( channel._scale );
            }
            _mapExpressionIndex.emplace( expression._expression, static_cast<uint32>( _listExpression.size() ) ); // 같은 이름이 겹치면 앞의 것이 남는다(옛 선형 찾기와 같다)
            _listExpression.push_back( std::move( input ) );
        }
    }

    void LiveLinkFaceSource::applyFrame( const LiveLinkFaceFrame& frame )
    {
        if ( frame._listValue.size() != _channelCount )
            return;
        for ( ExpressionInput& input : _listExpression )
        {
            input._value = 0.0f;
            for ( size_t index = 0; index < input._listChannelIndex.size(); ++index )
            {
                input._value += frame._listValue[input._listChannelIndex[index]] * input._listScale[index];
            }
        }
        _bHasFrame = SW_TRUE;
    }

    optional<uint32> LiveLinkFaceSource::findInputIndex( const hashed_string& expression ) const
    {
        const auto inputIt = _mapExpressionIndex.find( expression );
        if ( inputIt == _mapExpressionIndex.end() )
            return nullopt;
        return inputIt->second;
    }

    /** @brief 연결 표 파일 종류입니다(쓰는 컴포넌트가 시작할 때 한 번 읽어 공유 캐시는 두지 않는다. 로더는 카탈로그 편집기 · 맵 검사의 검증이 쓴다). */
    SW_ASSET_TYPE( LiveLinkFaceMapping, LiveLinkFaceMapping::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<LiveLinkFaceMapping>( MemoryTag::Animation ) ) );
} // namespace sw
