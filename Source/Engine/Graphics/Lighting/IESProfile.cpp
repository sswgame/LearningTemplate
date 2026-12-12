#include "pch.h"

#include "Engine/Graphics/Lighting/IESProfile.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Content/AssetIO.h"

namespace sw
{
    namespace
    {
        struct IESProfileInternal
        {
            /// @brief TILT 줄 뒤 숫자 머리의 수입니다 — 램프 수 · 램프 광속 · 칸델라 배율 · 수직각 수 · 수평각 수 · 광도계 종류 · 단위 · 폭 · 길이 · 높이, 안정기 계수 · 예약 · 입력 전력(LM-63-2002 5.x 절).
            static constexpr size_t kHeaderNumberCount = 13;
            static constexpr size_t kMultiplierIndex   = 2;
            static constexpr size_t kVerticalIndex     = 3;
            static constexpr size_t kHorizontalIndex   = 4;
            static constexpr size_t kPhotometricIndex  = 5;
            /// @brief 광도계 종류 Type C(수직각 0° 가 빛 축) — LM-63 의 1. Type A · B 는 자동차 · 투광등용이라 받지 않는다(언리얼도 같다).
            static constexpr float32 kPhotometricTypeC = 1.0f;
            /// @brief 각 수의 상한입니다. 실제 파일은 수직 181 · 수평 361 안이다 — 깨진 머리가 큰 할당을 만들지 않게 막는다.
            static constexpr float32 kMaxAngleCount = 4096.0f;
            static constexpr float32 kFullTurn      = 360.0f;
            static constexpr float32 kHalfTurn      = 180.0f;
            static constexpr float32 kQuarterTurn   = 90.0f;
            static constexpr float32 kThreeQuarter  = 270.0f;

            /** @brief 오름차순 @p listAngle 에서 @p angle 을 감싸는 두 칸과 그 사이 비율입니다. 범위 밖이면 끝 칸으로 붙인다. */
            static void findSegment( const vector<float32>& listAngle, float32 angle, size_t& outLower, float32& outFraction )
            {
                outLower    = 0;
                outFraction = 0.0f;
                if ( listAngle.size() < 2 || angle <= listAngle.front() )
                    return;
                if ( angle >= listAngle.back() )
                {
                    outLower    = listAngle.size() - 2;
                    outFraction = 1.0f;
                    return;
                }
                size_t upper = 1;
                while ( listAngle[upper] < angle )
                {
                    ++upper;
                }
                outLower           = upper - 1;
                const float32 span = listAngle[upper] - listAngle[outLower];
                outFraction        = span > 0.0f ? ( angle - listAngle[outLower] ) / span : 0.0f;
            }

            /** @brief @p listAngle 이 모두 유한하고 엄격한 오름차순이면 true 입니다. */
            static bool isAscending( const vector<float32>& listAngle )
            {
                for ( size_t index = 0; index < listAngle.size(); ++index )
                {
                    const bool bNotAbovePrevious = index > 0 && listAngle[index] <= listAngle[index - 1];
                    if ( MathUtil::isFinite( listAngle[index] ) == false || bNotAbovePrevious )
                        return false;
                }
                return true;
            }

            /** @brief @p text 에서 줄 머리의 `TILT=` 위치입니다. 없으면 npos 입니다. */
            static size_t findTiltLine( string_view text )
            {
                constexpr string_view kTilt = "TILT=";
                for ( size_t position = text.find( kTilt ); position != string_view::npos; position = text.find( kTilt, position + 1 ) )
                {
                    const bool bAtLineStart = position == 0 || text[position - 1] == '\n' || text[position - 1] == '\r';
                    if ( bAtLineStart )
                        return position;
                }
                return string_view::npos;
            }
        };
    } // namespace

    expected<IESProfile> IESProfile::parse( string_view text )
    {
        using Internal = IESProfileInternal;
        // TILT= 줄 앞은 판 줄과 [키워드] 줄이다. 광도 계산에 쓰지 않아 읽지 않는다.
        const size_t tiltPosition = Internal::findTiltLine( text );
        if ( tiltPosition == string_view::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES file has no TILT= line" } );
        const size_t      valueStart = tiltPosition + string_view{ "TILT=" }.size();
        const size_t      lineEnd    = text.find_first_of( "\r\n", valueStart );
        const string_view tiltValue  = StringUtil::trim( text.substr( valueStart, lineEnd == string_view::npos ? string_view::npos : lineEnd - valueStart ) );
        const string_view body       = lineEnd == string_view::npos ? string_view{} : text.substr( lineEnd );

        vector<float32> listNumber;
        bool            bAllNumbers = true;
        StringUtil::forEachToken( body, " \t\r\n,", [&]( string_view token )
        {
            float32 value = 0.0f;
            bAllNumbers   = StringUtil::parseFloat( token, value ) && MathUtil::isFinite( value );
            if ( bAllNumbers )
                listNumber.push_back( value );
            return bAllNumbers;
        } );
        if ( bAllNumbers == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES file holds a token that is not a number after TILT" } );

        size_t cursor = 0;
        if ( tiltValue == "INCLUDE" )
        {
            // 램프-기구 배치 · 기울기 각 수 · 각 · 배율. 기울기 보정은 쓰지 않는다.
            const bool bTiltCountUnusable = listNumber.size() < 2 || listNumber[1] < 0.0f || listNumber[1] > Internal::kMaxAngleCount;
            if ( bTiltCountUnusable )
                return unexpected( Error{ ErrorKind::InvalidArgument, "IES TILT=INCLUDE data is truncated" } );
            cursor = 2 + 2 * static_cast<size_t>( listNumber[1] );
        }
        else if ( tiltValue != "NONE" )
        {
            return unexpected( Error{ ErrorKind::Unsupported, "IES TILT file reference is not supported", tiltValue } );
        }
        if ( listNumber.size() < cursor + Internal::kHeaderNumberCount )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES file header is truncated" } );

        const float32 multiplier      = listNumber[cursor + Internal::kMultiplierIndex];
        const float32 verticalCount   = listNumber[cursor + Internal::kVerticalIndex];
        const float32 horizontalCount = listNumber[cursor + Internal::kHorizontalIndex];
        if ( listNumber[cursor + Internal::kPhotometricIndex] != Internal::kPhotometricTypeC )
            return unexpected( Error{ ErrorKind::Unsupported, "IES photometric type is not Type C" } );
        const bool bCountOutOfRange = verticalCount < 1.0f || horizontalCount < 1.0f || verticalCount > Internal::kMaxAngleCount || horizontalCount > Internal::kMaxAngleCount;
        const bool bCountFractional = verticalCount != MathUtil::floor( verticalCount ) || horizontalCount != MathUtil::floor( horizontalCount );
        const bool bCountInvalid    = bCountOutOfRange || bCountFractional;
        if ( bCountInvalid || multiplier < 0.0f )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES angle counts or candela multiplier are out of range" } );
        cursor += Internal::kHeaderNumberCount;

        const size_t verticalSize   = static_cast<size_t>( verticalCount );
        const size_t horizontalSize = static_cast<size_t>( horizontalCount );
        if ( listNumber.size() < cursor + verticalSize + horizontalSize + verticalSize * horizontalSize )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES file has fewer candela values than its angle counts" } );

        IESProfile profile;
        profile._listVerticalAngle.assign( listNumber.begin() + static_cast<ptrdiff_t>( cursor ), listNumber.begin() + static_cast<ptrdiff_t>( cursor + verticalSize ) );
        cursor += verticalSize;
        profile._listHorizontalAngle.assign( listNumber.begin() + static_cast<ptrdiff_t>( cursor ), listNumber.begin() + static_cast<ptrdiff_t>( cursor + horizontalSize ) );
        cursor += horizontalSize;
        if ( Internal::isAscending( profile._listVerticalAngle ) == false || Internal::isAscending( profile._listHorizontalAngle ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "IES angles are not strictly ascending" } );
        profile._listCandela.reserve( verticalSize * horizontalSize );
        for ( size_t index = 0; index < verticalSize * horizontalSize; ++index )
        {
            const float32 candela = listNumber[cursor + index];
            if ( candela < 0.0f )
                return unexpected( Error{ ErrorKind::InvalidArgument, "IES candela value is negative" } );
            profile._listCandela.push_back( candela * multiplier );
        }
        profile.bakeTable( profile._listBakedValue );
        return profile;
    }

    bool IESProfile::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "IESProfile.NotFound", "IES profile '%#' could not be read - lights using it draw without a profile", assetID.view() );
            return false;
        }
        expected<IESProfile> parsed = parse( text );
        if ( parsed.has_value() == false )
        {
            SW_LOG_ERROR_ID( "IESProfile.ParseFailed", "IES profile '%#' is not a readable LM-63 Type C file: %# %# - lights using it draw without a profile", assetID.view(),
                             parsed.error().message(), parsed.error().detail() );
            return false;
        }
        *this = std::move( *parsed );
        return true;
    }

    float32 IESProfile::findMaxCandela() const
    {
        float32 maxCandela = 0.0f;
        for ( const float32 candela : _listCandela )
        {
            maxCandela = MathUtil::max( maxCandela, candela );
        }
        return maxCandela;
    }

    float32 IESProfile::foldHorizontal( float32 horizontalDegrees ) const
    {
        using Internal = IESProfileInternal;
        float32 angle  = MathUtil::fmod( horizontalDegrees, Internal::kFullTurn );
        if ( angle < 0.0f )
            angle += Internal::kFullTurn;
        if ( _listHorizontalAngle.size() < 2 )
            return angle; // 축 대칭 — 줄이 하나라 각을 보지 않는다
        const float32 first = _listHorizontalAngle.front();
        const float32 last  = _listHorizontalAngle.back();
        if ( last <= Internal::kQuarterTurn + MathUtil::kCoarseEpsilon )
        {
            // 사분면 대칭: 0° ~ 90° 하나가 네 사분면을 덮는다.
            angle = angle > Internal::kHalfTurn ? Internal::kFullTurn - angle : angle;
            return angle > Internal::kQuarterTurn ? Internal::kHalfTurn - angle : angle;
        }
        if ( last <= Internal::kHalfTurn + MathUtil::kCoarseEpsilon )
            return angle > Internal::kHalfTurn ? Internal::kFullTurn - angle : angle; // 0° ~ 180° 평면 대칭
        if ( first >= Internal::kQuarterTurn - MathUtil::kCoarseEpsilon && last <= Internal::kThreeQuarter + MathUtil::kCoarseEpsilon )
        {
            // 2019 판의 90° ~ 270° 평면 대칭(90° · 270° 평면이 거울).
            if ( angle < Internal::kQuarterTurn )
                return Internal::kHalfTurn - angle;
            return angle > Internal::kThreeQuarter ? Internal::kFullTurn + Internal::kHalfTurn - angle : angle;
        }
        return angle;
    }

    float32 IESProfile::sampleCandela( float32 verticalDegrees, float32 horizontalDegrees ) const
    {
        using Internal = IESProfileInternal;
        if ( _listVerticalAngle.empty() || _listHorizontalAngle.empty() )
            return 0.0f;
        // 표가 덮지 않는 수직각(아래 반구만 잰 기구의 위쪽 등)은 빛이 나가지 않는다.
        if ( verticalDegrees < _listVerticalAngle.front() - MathUtil::kCoarseEpsilon || verticalDegrees > _listVerticalAngle.back() + MathUtil::kCoarseEpsilon )
            return 0.0f;
        size_t  verticalLower = 0;
        float32 verticalFraction{ 0.0f };
        Internal::findSegment( _listVerticalAngle, verticalDegrees, verticalLower, verticalFraction );
        size_t  horizontalLower = 0;
        float32 horizontalFraction{ 0.0f };
        Internal::findSegment( _listHorizontalAngle, foldHorizontal( horizontalDegrees ), horizontalLower, horizontalFraction );

        const size_t verticalSize    = _listVerticalAngle.size();
        const size_t verticalUpper   = MathUtil::min( verticalLower + 1, verticalSize - 1 );
        const size_t horizontalUpper = MathUtil::min( horizontalLower + 1, _listHorizontalAngle.size() - 1 );
        const auto   readCandela     = [&]( size_t horizontal, size_t vertical )
        { return _listCandela[horizontal * verticalSize + vertical]; };
        const float32 lowerRow = MathUtil::lerp( readCandela( horizontalLower, verticalLower ), readCandela( horizontalLower, verticalUpper ), verticalFraction );
        const float32 upperRow = MathUtil::lerp( readCandela( horizontalUpper, verticalLower ), readCandela( horizontalUpper, verticalUpper ), verticalFraction );
        return MathUtil::lerp( lowerRow, upperRow, horizontalFraction );
    }

    void IESProfile::bakeTable( vector<float32>& outListValue ) const
    {
        using Internal = IESProfileInternal;
        outListValue.assign( static_cast<size_t>( kBakedVerticalCount ) * kBakedHorizontalCount, 0.0f );
        const float32 maxCandela = findMaxCandela();
        if ( maxCandela <= 0.0f )
            return; // 빛이 없는 프로필 — 표가 모두 0 이다
        for ( uint32 horizontal = 0; horizontal < kBakedHorizontalCount; ++horizontal )
        {
            const float32 horizontalDegrees = Internal::kFullTurn * static_cast<float32>( horizontal ) / static_cast<float32>( kBakedHorizontalCount );
            for ( uint32 vertical = 0; vertical < kBakedVerticalCount; ++vertical )
            {
                const float32 verticalDegrees                                                    = Internal::kHalfTurn * static_cast<float32>( vertical ) / static_cast<float32>( kBakedVerticalCount - 1 );
                outListValue[static_cast<size_t>( horizontal ) * kBakedVerticalCount + vertical] = sampleCandela( verticalDegrees, horizontalDegrees ) / maxCandela;
            }
        }
    }
} // namespace sw

namespace sw
{
    SW_SHARED_ASSET_CACHE( IESProfile, IESProfile, IESProfile::kAssetType.withLoader( AssetTypeLoader::of<IESProfile>( MemoryTag::RenderCPU ) ) );
} // namespace sw
