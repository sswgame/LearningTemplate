#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"

#include "Core/Container/EnumArray.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    // Chat 키트의 글(엔진 현지화 폴더의 `kits/chat/`) — 이 모듈이 올라온 동안 조회 사슬에 든다(언리얼 플러그인 현지화 타깃)
    SW_STATIC_REGISTRATION( LocalizationModuleProject, ChatKit, "common/localization/kits/chat/chat.locproject.xml" );

    namespace
    {
        constexpr utf8 kChatWorldChannelLayout[]  = "world.%s";
        constexpr utf8 kChatGuildChannelLayout[]  = "guild.%x";
        constexpr utf8 kChatPartyChannelLayout[]  = "party.%x";
        constexpr utf8 kChatCustomChannelLayout[] = "custom.%s";
        /** @brief 귓속말 기록 키 `whisper.<작은 계정>.<큰 계정>` 입니다. */
        constexpr utf8 kChatWhisperChannelLayout[] = "whisper.%x.%x";

        struct ChatTypesInternal
        {
            using MatchFunction = bool ( * )( string_view );

            template <const utf8* kLayout>
            static bool isNamed( string_view channelID )
            {
                string_view name;
                return ServiceKey<kLayout>::tryParse( channelID, name ) && name.empty() == false;
            }

            template <const utf8* kLayout>
            static bool isNumbered( string_view channelID )
            {
                uint64 id = 0;
                return ServiceKey<kLayout>::tryParse( channelID, id );
            }

            static bool isWhisper( string_view channelID )
            {
                AccountID low  = kInvalidAccountID;
                AccountID high = kInvalidAccountID;
                return ChatChannelID::tryParseWhisper( channelID, low, high );
            }
        };
    } // namespace

    bool ChatChannelID::tryParse( string_view channelID, ChatChannelType& outType )
    {
        if ( StringUtil::isTokenText( channelID, ChatLimit::kMaxChannelIDSize, "_." ) == false )
            return false;
        using Internal = ChatTypesInternal;
        // 종류마다 그 모양을 읽는 함수다. 줄 순서는 `ChatChannelType` 열거자 순서이고, 종류를 더하면 줄 수가 어긋나 컴파일이 멈춘다.
        static constexpr auto kArrMatch = EnumArray<ChatChannelType, Internal::MatchFunction>::makeKeyed( {
            {  ChatChannelType::World,       &Internal::isNamed<kChatWorldChannelLayout>},
            {  ChatChannelType::Guild,    &Internal::isNumbered<kChatGuildChannelLayout>},
            {  ChatChannelType::Party,    &Internal::isNumbered<kChatPartyChannelLayout>},
            { ChatChannelType::Custom,      &Internal::isNamed<kChatCustomChannelLayout>},
            {ChatChannelType::Whisper,                              &Internal::isWhisper},
            {ChatChannelType::Channel, &Internal::isNumbered<kServiceChannelScopeFormat>},
        } );
        return EnumRange<ChatChannelType>::tryGetEnumIf( [channelID]( ChatChannelType type )
        { return kArrMatch[type]( channelID ); }, outType );
    }

    bool ChatChannelID::tryParseWhisper( string_view channelID, AccountID& outLow, AccountID& outHigh )
    {
        AccountID low  = kInvalidAccountID;
        AccountID high = kInvalidAccountID;
        // `makeWhisper` 는 두 계정을 오름차순으로 넣고 같은 계정끼리는 만들지 않는다. 순서가 다른 id 는 같은 쌍의 다른 채널이 되므로 받지 않는다
        if ( ServiceKey<kChatWhisperChannelLayout>::tryParse( channelID, low, high ) == false || low >= high )
            return false;
        outLow  = low;
        outHigh = high;
        return true;
    }

    string ChatChannelID::makeGuild( uint64 guildID )
    {
        return ServiceKey<kChatGuildChannelLayout>{ guildID }.str();
    }

    string ChatChannelID::makeParty( uint64 partyID )
    {
        return ServiceKey<kChatPartyChannelLayout>{ partyID }.str();
    }

    string ChatChannelID::makeChannel( uint64 channelNumber )
    {
        return ServiceKey<kServiceChannelScopeFormat>{ channelNumber }.str();
    }

    string ChatChannelID::makeWhisper( AccountID first, AccountID second )
    {
        const AccountID low  = first < second ? first : second;
        const AccountID high = first < second ? second : first;
        return ServiceKey<kChatWhisperChannelLayout>{ low, high }.str();
    }

    string ChatChannelID::makeWhisperPrefix()
    {
        return ServiceKey<kChatWhisperChannelLayout>::makePrefix();
    }
} // namespace sw
