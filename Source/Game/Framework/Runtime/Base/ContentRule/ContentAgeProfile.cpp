#include "pch.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentAgeProfile.h"

#include "Core/Base/CharUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct ContentAgeProfileInternal
        {
            static constexpr int32 kSaltSize   = 16;
            static constexpr int32 kDigestSize = 32;
            // shortcut: 4 ~ 8 자리 PIN 은 파일을 읽은 사람에게 어떤 해시로도 버티지 못한다(저장소가 장치 키로 봉인하고 화면은 시도를 막는다). 서버 계정 PIN 을 두면 Argon2id 로 올린다.
            static constexpr int32 kHashRounds = 20000;
            static constexpr int32 kMaxAge     = 150;
            static constexpr int32 kLastMonth  = 12;

            static bool isPinText( string_view pin, int32 digits )
            {
                if ( static_cast<int32>( pin.size() ) != digits )
                    return false;
                for ( const utf8 c : pin )
                {
                    if ( CharUtil::isDigit( c ) == false )
                        return false;
                }
                return true;
            }

            static bool hashPin( INetSecurityProvider& provider, string_view pin, string_view saltHex, string& outHex )
            {
                vector<uint8> salt;
                if ( HexUtil::decodeBytes( saltHex, salt ) == false || salt.empty() )
                    return false;
                vector<uint8> input = salt;
                for ( const utf8 c : pin )
                {
                    input.push_back( static_cast<uint8>( c ) );
                }
                uint8 arrDigest[kDigestSize]{};
                for ( int32 round = 0; round < kHashRounds; ++round )
                {
                    if ( provider.tryComputeSHA256( input.data(), static_cast<int32>( input.size() ), arrDigest ) == false )
                        return false;
                    input = salt;
                    input.insert( input.end(), arrDigest, arrDigest + kDigestSize );
                }
                outHex = HexUtil::encodeBytes( arrDigest, kDigestSize );
                return true;
            }
        };
    } // namespace

    int32 ContentAgeProfile::computeAge( int32 birthYear, int32 birthMonth, const CalendarDate& today )
    {
        const bool bMonthValid = 1 <= birthMonth && birthMonth <= ContentAgeProfileInternal::kLastMonth;
        const bool bFuture     = birthYear > today._year || ( birthYear == today._year && birthMonth > today._month );
        if ( bMonthValid == false || bFuture )
            return kUnknown;
        const int64 age = today._year - birthYear - ( today._month < birthMonth ? 1 : 0 );
        return age <= ContentAgeProfileInternal::kMaxAge ? static_cast<int32>( age ) : kUnknown;
    }

    int32 ContentAgeProfile::findBand( const vector<ContentAgeBand>& listBand, int32 age )
    {
        int32 found = kUnknown;
        for ( const ContentAgeBand& band : listBand )
        {
            if ( band._minAge <= age )
                found = MathUtil::max( found, band._minAge );
        }
        return found;
    }

    int32 ContentAgeProfile::getPlayerAge() const
    {
        if ( _band == kUnknown )
            return _lockAge;
        return _lockAge == kUnknown ? _band : MathUtil::min( _band, _lockAge );
    }

    bool ContentAgeProfile::submitBirthDate( int32 birthYear, int32 birthMonth, const CalendarDate& today, const vector<ContentAgeBand>& listBand )
    {
        if ( _band != kUnknown )
            return false;
        const int32 age = computeAge( birthYear, birthMonth, today );
        if ( age == kUnknown )
            return false;
        _band = findBand( listBand, age );
        return _band != kUnknown;
    }

    bool ContentAgeProfile::setPin( INetSecurityProvider& provider, string_view oldPin, string_view newPin, const ContentRatingPolicy& policy, int64 unixSeconds )
    {
        if ( ContentAgeProfileInternal::isPinText( newPin, policy._pinDigits ) == false )
            return false;
        if ( hasPin() && verifyPin( provider, oldPin, policy, unixSeconds ) == false )
            return false;
        uint8 arrSalt[ContentAgeProfileInternal::kSaltSize]{};
        if ( provider.fillRandomBytes( arrSalt, ContentAgeProfileInternal::kSaltSize ) == false )
            return false;
        const string salt = HexUtil::encodeBytes( arrSalt, ContentAgeProfileInternal::kSaltSize );
        string       hash;
        if ( ContentAgeProfileInternal::hashPin( provider, newPin, salt, hash ) == false )
            return false;
        // 처음 만든 PIN 만 신뢰를 정한다 — 바꾸기는 옛 PIN 의 신뢰를 잇는다
        if ( hasPin() == false )
            _bTrustedPin = _band == kUnknown || _band >= kAdultAge;
        _pinSalt = salt;
        _pinHash = std::move( hash );
        return true;
    }

    bool ContentAgeProfile::verifyPin( INetSecurityProvider& provider, string_view pin, const ContentRatingPolicy& policy, int64 unixSeconds )
    {
        if ( hasPin() == false || unixSeconds < _lockedUntil )
            return false;
        string     hash;
        const bool bMatch = ContentAgeProfileInternal::hashPin( provider, pin, _pinSalt, hash ) && hash == _pinHash;
        if ( bMatch )
        {
            _pinFailures = 0;
            return true;
        }
        if ( ++_pinFailures >= policy._maxPinAttempts )
        {
            _pinFailures = 0;
            _lockedUntil = unixSeconds + policy._pinLockoutSeconds;
        }
        return false;
    }

    void ContentAgeProfile::addPlaySeconds( int64 day, int32 seconds )
    {
        if ( day != _playDay )
        {
            _playDay      = day;
            _playSeconds  = 0;
            _extraMinutes = 0;
        }
        _playSeconds += seconds;
    }

    string ContentAgeProfile::serialize() const
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "band=%#;lock=%#;salt=%#;hash=%#;", _band, _lockAge, _pinSalt.c_str(), _pinHash.c_str() );
        builder.appendFormat( "trusted=%#;failures=%#;until=%#;", _bTrustedPin ? 1 : 0, _pinFailures, _lockedUntil );
        builder.appendFormat( "day=%#;seconds=%#;extra=%#;", _playDay, _playSeconds, _extraMinutes );
        return builder.toString();
    }

    bool ContentAgeProfile::deserialize( string_view text )
    {
        ContentAgeProfile read;
        bool              bValid = true;
        StringUtil::forEachToken( text, ";", [&]( string_view entry )
        {
            const size_t equals = entry.find( '=' );
            if ( equals == string_view::npos )
            {
                bValid = false;
                return;
            }
            const string_view key    = entry.substr( 0, equals );
            const string_view value  = entry.substr( equals + 1 );
            int64             number = 0;
            if ( key == "salt" )
            {
                read._pinSalt = string( value );
            }
            else if ( key == "hash" )
            {
                read._pinHash = string( value );
            }
            else if ( StringUtil::parseInt64( value, number ) )
            {
                // 여기부터는 수 칸이다.
                if ( key == "band" )
                    read._band = static_cast<int32>( number );
                else if ( key == "lock" )
                    read._lockAge = static_cast<int32>( number );
                else if ( key == "trusted" )
                    read._bTrustedPin = number != 0;
                else if ( key == "failures" )
                    read._pinFailures = static_cast<int32>( number );
                else if ( key == "until" )
                    read._lockedUntil = number;
                else if ( key == "day" )
                    read._playDay = number;
                else if ( key == "seconds" )
                    read._playSeconds = static_cast<int32>( number );
                else if ( key == "extra" )
                    read._extraMinutes = static_cast<int32>( number );
                else
                    bValid = false;
            }
            else
            {
                bValid = false;
            }
        } );
        *this = bValid ? std::move( read ) : ContentAgeProfile{};
        return bValid;
    }
} // namespace sw
