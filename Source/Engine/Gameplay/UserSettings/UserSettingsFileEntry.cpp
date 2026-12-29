#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsFileEntry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/JSON/RawJSONText.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    /** @brief 파일에 적힌 값 하나입니다(`values` 의 `"<설정 id>": 값`). 원문으로 받아야 이 빌드가 모르는 값을 형식까지 그대로 다시 쓴다. */
    REFLECT()
    struct UserSettingsFileValue
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key;
        PROPERTY( Required )
        RawJSONText _rawJSON;
    };

    /** @brief `versions` 객체입니다. 이름은 스키마의 주인이다. */
    REFLECT()
    struct UserSettingsFileVersions
    {
        REFLECT_BODY();

        PROPERTY()
        ExtraAttributeList<UserSettingsFileOwnerVersion> _listOwner;
    };

    /** @brief `values` 객체입니다. 이름은 설정 id 다. */
    REFLECT()
    struct UserSettingsFileValues
    {
        REFLECT_BODY();

        PROPERTY()
        ExtraAttributeList<UserSettingsFileValue> _listValue;
    };

    /** @brief 사용자 파일(`usersettings.json`)의 뿌리 스키마입니다. */
    REFLECT()
    struct UserSettingsFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        UserSettingsFileVersions _versions;
        PROPERTY( Required )
        UserSettingsFileValues _values;
        /** @brief 이 빌드가 모르는 뿌리 칸입니다. 새 빌드가 칸을 더한 파일을 깨진 파일로 치우지 않으려고 받고, 쓰지 않는다. */
        PROPERTY()
        ExtraAttributeList<UserSettingsFileValue> _listUnknown;
    };

    namespace
    {
        struct UserSettingsFileEntryInternal
        {
            /** @brief 한 줄 JSON 원문을 설정 값의 글로 바꿉니다. 숫자 · 불리언은 쓰인 그대로이고, null · 배열 · 오브젝트는 빈 글입니다. */
            static string toText( string_view rawJSON )
            {
                if ( rawJSON.empty() )
                    return {};
                switch ( rawJSON.front() )
                {
                    case '"':
                    {
                        return JSONDocument::unescapeString( rawJSON.substr( 1, rawJSON.size() - 2 ) ); // 원문은 닫는 따옴표로 끝난다
                    }
                    case 'n':
                    case '[':
                    case '{':
                    {
                        return {};
                    }
                    default:
                    {
                        return string( rawJSON );
                    }
                }
            }

            /** @brief 파일이 적은 주인 @p owner 의 판입니다. 파일에 없는 주인은 저장할 때 없던 스키마라 올릴 값도 없다 — 지금 판이다. */
            static uint32 getOwnerVersion( const UserSettingsFileVersions& versions, const UserSettingsSchemaOwner& owner )
            {
                for ( const UserSettingsFileOwnerVersion& written : versions._listOwner )
                {
                    if ( written._owner == owner._owner )
                        return written._version;
                }
                return owner._version;
            }

            /** @brief 주인 @p owner 의 판 @p fromVersion 단계를 적힌 순서대로 목록에 적용합니다. */
            static void applyUpgradeSteps( const UserSettingsSchemaOwner& owner, uint32 fromVersion, vector<UserSettingsFileEntry>& inoutListEntry,
                                           [[maybe_unused]] string_view sourceName )
            {
                for ( const UserSettingsUpgradeStep& step : owner._listUpgradeStep )
                {
                    if ( step._fromVersion != fromVersion )
                        continue;
                    VectorUtil::removeIf( inoutListEntry, [&step]( UserSettingsFileEntry& entry )
                    {
                        if ( StringUtil::equals( entry._key, step._key ) == false )
                            return false;
                        switch ( step._operation )
                        {
                            case UserSettingsUpgradeOperation::Rename:
                            {
                                entry._key = step._newKey;
                                break;
                            }
                            case UserSettingsUpgradeOperation::Remove:
                            {
                                return true;
                            }
                            case UserSettingsUpgradeOperation::MapValue:
                            {
                                if ( StringUtil::equals( entry._value, step._fromValue ) )
                                {
                                    entry._value = step._toValue;
                                    entry._rawJSON.clear();
                                }
                                break;
                            }
                            case UserSettingsUpgradeOperation::Scale:
                            {
                                float64 number{ 0.0 };
                                if ( StringUtil::parseDouble( entry._value, number ) )
                                {
                                    utf8 arrBuffer[constant::buffer::kMax64]{};
                                    StringUtil::formatNumber( arrBuffer, constant::buffer::kMax64, number * step._scale );
                                    entry._value = arrBuffer;
                                    entry._rawJSON.clear();
                                }
                                break;
                            }
                        }
                        return false;
                    } );
                }
                SW_LOG_TRACE_ID( "UserSettings.UpgradedUserSettingsVersion", "%#: upgraded user settings '%#' from version %#", sourceName, owner._owner.c_str(), fromVersion );
            }
        };
    } // namespace

    UserSettingsFileReadResult UserSettingsFileEntry::parseJSON( string_view jsonText, string_view sourceName, const UserSettingsSchema& schema,
                                                                 UserSettingsFileContent& outContent )
    {
        using Internal           = UserSettingsFileEntryInternal;
        outContent               = {};
        const auto [file, bRead] = JSONFields::readText<UserSettingsFile>( jsonText, sourceName );
        if ( bRead == false )
        {
            SW_LOG_ERROR_ID( "UserSettings.UserSettingsNotValid", "사용자 설정 '%#' 의 형식이 틀렸다(까닭은 앞의 오류)", sourceName );
            return UserSettingsFileReadResult::Unreadable;
        }

        // 주인마다 판을 먼저 다 본다 — 한 주인이라도 이 빌드보다 새면 내용을 하나도 쓰지 않는다.
        const vector<UserSettingsSchemaOwner>& listOwner = schema.getOwners();
        vector<uint32>                         listFileVersion;
        for ( const UserSettingsSchemaOwner& owner : listOwner )
        {
            const uint32 fileVersion = Internal::getOwnerVersion( file._versions, owner );
            if ( fileVersion > owner._version )
            {
                SW_LOG_WARNING_ID( "UserSettings.UserSettingsVersionNewer", "User settings '%#' has '%#' version %#, newer than this build (%#) - the file is not used",
                                   sourceName, owner._owner.c_str(), fileVersion, owner._version );
                return UserSettingsFileReadResult::NewerThanBuild;
            }
            listFileVersion.push_back( fileVersion );
        }
        for ( const UserSettingsFileOwnerVersion& written : file._versions._listOwner )
        {
            if ( schema.findOwner( written._owner ) == nullptr )
                outContent._listForeignOwner.push_back( written );
        }
        for ( const UserSettingsFileValue& value : file._values._listValue )
        {
            outContent._listEntry.push_back( UserSettingsFileEntry{ value._key, Internal::toText( value._rawJSON._text ), value._rawJSON._text } );
        }
        for ( size_t ownerIndex = 0; ownerIndex < listOwner.size(); ++ownerIndex )
        {
            for ( uint32 version = listFileVersion[ownerIndex]; version < listOwner[ownerIndex]._version; ++version )
            {
                Internal::applyUpgradeSteps( listOwner[ownerIndex], version, outContent._listEntry, sourceName );
            }
        }
        return UserSettingsFileReadResult::Read;
    }

    expected<string> UserSettingsFileEntry::makeJSON( const UserSettingsSchema& schema, const vector<UserSettingsWriteEntry>& listEntry,
                                                      const UserSettingsFileContent& carried )
    {
        JSONDocument    doc;
        const JSONValue root = doc.makeObject();
        // 키는 읽기 스키마(`UserSettingsFile`)의 칸 이름이다 — 두 곳에 따로 적지 않는다.
        const UserSettingsFile layout{};
        const JSONValue        versions = root.set( XMLFields::getFieldAttributeName( layout, layout._versions ) );
        versions.setObject();
        for ( const UserSettingsSchemaOwner& owner : schema.getOwners() )
        {
            versions.set( owner._owner.c_str() ).setUint( owner._version );
        }
        for ( const UserSettingsFileOwnerVersion& foreign : carried._listForeignOwner )
        {
            versions.set( foreign._owner.c_str() ).setUint( foreign._version );
        }
        const JSONValue values = root.set( XMLFields::getFieldAttributeName( layout, layout._values ) );
        values.setObject();

        // 이 빌드가 모르는 키는 원문 그대로 다시 쓴다(다른 구성 · 다른 판 빌드의 값). 원문이 없으면(올림 단계가 바꿨다) 글로 쓴다.
        for ( const UserSettingsFileEntry& entry : carried._listEntry )
        {
            const JSONValue field = values.set( entry._key );
            if ( field.assignRawText( entry._rawJSON ) == false )
                field.setString( entry._value );
        }

        for ( const UserSettingsWriteEntry& entry : listEntry )
        {
            const JSONValue          field     = values.set( entry._def._id.c_str() );
            const ReflectBuiltinType valueType = UserSettingsSchema::getTypeTraits( entry._def._type )._valueType;
            bool                     bValue{ false };
            float64                  number{ 0.0 };
            if ( valueType == ReflectBuiltinType::Bool && StringUtil::tryParseBool( entry._value, bValue ) )
                field.setBool( bValue );
            else if ( valueType == ReflectBuiltinType::Number && StringUtil::parseDouble( entry._value, number ) )
                field.setFloat( number );
            else
                field.setString( entry._value ); // 읽지 못한 글을 false · 0 으로 바꿔 저장하지 않는다 — 다음 읽기가 거절하고 알린다
        }
        return doc.dump( 4 );
    }
} // namespace sw

#include "UserSettingsFileEntry.cpp.gen.inl"
