#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Localization/LocalizationSubsystem.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    // Chat 키트의 글(엔진 현지화 폴더의 `kits/chat/`) — 이 모듈이 올라온 동안 조회 사슬에 든다(언리얼 플러그인 현지화 타깃)
    SW_LOCALIZATION_PROJECT( ChatKit, "engine/localization/kits/chat/chat.locproject.xml" );
} // namespace sw

namespace sw
{
    namespace
    {
        struct ChatWorldChannelShape
        {
            static constexpr const utf8* kLayout = "world.%s";
        };
        struct ChatGuildChannelShape
        {
            static constexpr const utf8* kLayout = "guild.%x";
        };
        struct ChatPartyChannelShape
        {
            static constexpr const utf8* kLayout = "party.%x";
        };
        struct ChatCustomChannelShape
        {
            static constexpr const utf8* kLayout = "custom.%s";
        };
        /** @brief 귓속말 기록 키 `whisper.<작은 계정>.<큰 계정>` 입니다. */
        struct ChatWhisperChannelShape
        {
            static constexpr const utf8* kLayout = "whisper.%x.%x";
        };

        struct ChatTypesInternal
        {
            using MatchFunction = bool ( * )( string_view );

            static bool isIDCharacter( utf8 ch ) { return CharUtil::isLower( ch ) || CharUtil::isDigit( ch ) || CharUtil::isAnyOf( ch, "_." ); }

            template <typename TShape>
            static bool isNamed( string_view channelID )
            {
                string_view name;
                return ServiceKey<TShape>::tryParse( channelID, name ) && name.empty() == false;
            }

            template <typename TShape>
            static bool isNumbered( string_view channelID )
            {
                uint64 id = 0;
                return ServiceKey<TShape>::tryParse( channelID, id );
            }

            static bool isWhisper( string_view channelID )
            {
                AccountID low  = kInvalidAccountID;
                AccountID high = kInvalidAccountID;
                return ChatChannelID::tryParseWhisper( channelID, low, high );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ChatChannelID::tryParse( string_view channelID, ChatChannelKind& outKind )
    {
        if ( channelID.empty() || channelID.size() > static_cast<size_t>( ChatLimit::kMaxChannelIDSize ) )
            return false;
        for ( const utf8 ch : channelID )
        {
            if ( ChatTypesInternal::isIDCharacter( ch ) == false )
                return false;
        }
        using Internal = ChatTypesInternal;
        // 종류마다 그 모양을 읽는 함수다. 줄 순서는 `ChatChannelKind` 열거자 순서이고, 종류를 더하면 줄 수가 어긋나 컴파일이 멈춘다.
        static constexpr auto kArrMatch = makeKeyedEnumTable<ChatChannelKind, Internal::MatchFunction>( {
            {  ChatChannelKind::World,    &Internal::isNamed<ChatWorldChannelShape>},
            {  ChatChannelKind::Guild, &Internal::isNumbered<ChatGuildChannelShape>},
            {  ChatChannelKind::Party, &Internal::isNumbered<ChatPartyChannelShape>},
            { ChatChannelKind::Custom,   &Internal::isNamed<ChatCustomChannelShape>},
            {ChatChannelKind::Whisper,                         &Internal::isWhisper},
        } );
        for ( const ChatChannelKind kind : EnumRange<ChatChannelKind>{} )
        {
            if ( kArrMatch[kind]( channelID ) )
            {
                outKind = kind;
                return true;
            }
        }
        return false;
    }

    bool ChatChannelID::tryParseWhisper( string_view channelID, AccountID& outLow, AccountID& outHigh )
    {
        AccountID low  = kInvalidAccountID;
        AccountID high = kInvalidAccountID;
        // `makeWhisper` 는 두 계정을 오름차순으로 넣고 같은 계정끼리는 만들지 않는다. 순서가 다른 id 는 같은 쌍의 다른 채널이 되므로 받지 않는다
        if ( ServiceKey<ChatWhisperChannelShape>::tryParse( channelID, low, high ) == false || low >= high )
            return false;
        outLow  = low;
        outHigh = high;
        return true;
    }

    string ChatChannelID::makeGuild( uint64 guildID )
    {
        return ServiceKey<ChatGuildChannelShape>{ guildID }.str();
    }

    string ChatChannelID::makeParty( uint64 partyID )
    {
        return ServiceKey<ChatPartyChannelShape>{ partyID }.str();
    }

    string ChatChannelID::makeWhisper( AccountID first, AccountID second )
    {
        const AccountID low  = first < second ? first : second;
        const AccountID high = first < second ? second : first;
        return ServiceKey<ChatWhisperChannelShape>{ low, high }.str();
    }

    string ChatChannelID::makeWhisperPrefix()
    {
        return ServiceKey<ChatWhisperChannelShape>::makePrefix();
    }
} // namespace sw
