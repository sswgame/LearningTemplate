#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"

#include "Core/File/FileUtil.h"

namespace sw
{
    /** @brief 제공자 파일의 뿌리입니다. */
    REFLECT()
    struct OnlineProviderFileContent
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "providers" )
        vector<OnlineProviderEntry> _listProvider{};
    };

    namespace
    {
        struct OnlineProviderFileInternal
        {
            /** @brief 대상이 "<옵션> (<경로>)" 인 오류입니다. */
            static Error makeFileError( const utf8* pMessage, const utf8* pProvidersOption, const AbsolutePath& providersFile )
            {
                Error error{ Error::Type::InvalidArgument, pMessage, pProvidersOption };
                error.appendDetail( " (" ).appendDetail( providersFile.str() ).appendDetail( ")" );
                return error;
            }
        };
    } // namespace

    expected<void> OnlineProviderFile::validateTypeOnly( const OnlineProviderEntry& entry )
    {
        if ( entry._listSetting.empty() )
            return {};
        return unexpected( Error{ Error::Type::InvalidArgument, "the development provider type takes no keys besides 'type'", entry._type } );
    }

    expected<vector<OnlineProviderEntry>> OnlineProviderFile::readEntries( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, const utf8* pProvidersOption,
                                                                           const utf8* pTrustOption )
    {
        using Internal = OnlineProviderFileInternal;
        if ( providersFile.has_value() == false )
        {
            if ( trustFile.has_value() == false )
                return vector<OnlineProviderEntry>{};
            Error error{ Error::Type::InvalidArgument, "the trust file option is set but the providers file option is not", pTrustOption };
            error.appendDetail( " without " ).appendDetail( pProvidersOption );
            return unexpected( error );
        }
        string jsonText;
        if ( FileUtil::readTextFile( *providersFile, jsonText ).has_value() == false )
            return unexpected( Internal::makeFileError( "cannot read the providers file", pProvidersOption, *providersFile ) );
        PropertyReadResult<OnlineProviderFileContent> content = JSONFields::readText<OnlineProviderFileContent>( jsonText, providersFile->str() );
        if ( content._bValid == false )
            return unexpected( Internal::makeFileError( "the providers file is not a JSON object with a 'providers' array of objects (the log names the key)", pProvidersOption, *providersFile ) );
        return std::move( content._value._listProvider );
    }
} // namespace sw

#include "OnlineProviderFile.cpp.gen.inl"
