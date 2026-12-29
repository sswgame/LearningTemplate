#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief 외형 프리셋 세이브 본문(JSON)입니다. 판(`_formatVersion`)이 `UserAppearancePresetStore::kFormat` 의 판이 아니면 읽지 않습니다. */
    REFLECT()
    struct UserAppearancePresetFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _formatVersion{ 0 }; ///< 세이브 판

        PROPERTY()
        vector<UserAppearancePresetRecord> _listPreset; ///< 저장한 순서의 프리셋

        /** @brief 같은 이름의 프리셋 둘과 빈 이름을 거절합니다 — 이름으로 찾으므로 뒤 것은 고르거나 지울 수 없다(`ConfigSubsystem::readConfigJSON` 이 부른다). */
        void validate( ValidationContext& context ) const;
    };

    namespace
    {
        struct UserAppearancePresetStoreInternal
        {
            /** @brief 플레이어가 적은 이름입니다. 줄바꿈은 이름 표시 한 줄을 깨뜨리므로 공백으로 바꿉니다. */
            static string sanitizeName( string_view name )
            {
                string result( name );
                for ( utf8& character : result )
                {
                    if ( character == '\n' || character == '\r' )
                        character = ' ';
                }
                return string( StringUtil::trim( string_view( result.c_str(), result.size() ) ) );
            }
        };
    } // namespace

    void UserAppearancePresetFile::validate( ValidationContext& context ) const
    {
        for ( size_t index = 0; index < _listPreset.size(); ++index )
        {
            if ( _listPreset[index]._name.empty() )
                context.addError( "UserAppearancePresetStore.EmptyName", "%#번째 프리셋의 이름이 비었다", static_cast<uint32>( index ) );
        }
        const UserAppearancePresetRecord* pDuplicate = VectorUtil::findDuplicateBy<&UserAppearancePresetRecord::_name>( _listPreset );
        if ( pDuplicate != nullptr )
            context.addError( "UserAppearancePresetStore.DuplicateName", "프리셋 이름 '%#' 이 두 번 있다", pDuplicate->_name.c_str() );
    }

    UserAppearancePresetStore::UserAppearancePresetStore()
        : _listPreset{}
    {
    }

    UserAppearancePresetRecord* UserAppearancePresetStore::findMutablePreset( string_view name )
    {
        return VectorUtil::findBy<&UserAppearancePresetRecord::_name>( _listPreset, name ); // 뷰와 직접 견준다(찾기마다 임시 글을 할당하지 않는다)
    }

    const UserAppearancePresetRecord* UserAppearancePresetStore::findPresetByName( string_view name ) const
    {
        return VectorUtil::findBy<&UserAppearancePresetRecord::_name>( _listPreset, name );
    }

    bool UserAppearancePresetStore::savePreset( string_view name, const AppearanceSelection& selection, const AppearanceDatabase& database )
    {
        const string cleanName = UserAppearancePresetStoreInternal::sanitizeName( name );
        if ( cleanName.empty() )
            return false;
        UserAppearancePresetRecord* pPreset = findMutablePreset( cleanName );
        if ( pPreset == nullptr )
        {
            _listPreset.push_back( UserAppearancePresetRecord{} );
            pPreset        = &_listPreset.back();
            pPreset->_name = cleanName;
        }
        pPreset->_code = AppearanceSelection::encode( selection, database );
        return true;
    }

    expected<void> UserAppearancePresetStore::decodePreset( string_view name, const AppearanceDatabase& database, AppearanceSelection& outSelection ) const
    {
        const UserAppearancePresetRecord* pPreset = findPresetByName( name );
        if ( pPreset == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "no preset with that name" } );
        return AppearanceSelection::decode( string_view( pPreset->_code ), database, outSelection );
    }

    bool UserAppearancePresetStore::removePreset( string_view name )
    {
        return VectorUtil::removeSingleBy<&UserAppearancePresetRecord::_name>( _listPreset, name ) > 0;
    }

    bool UserAppearancePresetStore::renamePreset( string_view fromName, string_view toName )
    {
        const string                cleanName     = UserAppearancePresetStoreInternal::sanitizeName( toName );
        UserAppearancePresetRecord* pPreset       = findMutablePreset( fromName );
        const bool                  bCannotRename = pPreset == nullptr || cleanName.empty() || findPresetByName( cleanName ) != nullptr;
        if ( bCannotRename )
            return false;
        pPreset->_name = cleanName;
        return true;
    }

    bool UserAppearancePresetStore::setFavorite( string_view name, bool bFavorite )
    {
        UserAppearancePresetRecord* pPreset = findMutablePreset( name );
        if ( pPreset == nullptr )
            return false;
        pPreset->_bFavorite = bFavorite;
        return true;
    }

    bool UserAppearancePresetStore::setThumbnailSlot( string_view name, string_view thumbnailSlot )
    {
        UserAppearancePresetRecord* pPreset = findMutablePreset( name );
        if ( pPreset == nullptr )
            return false;
        pPreset->_thumbnailSlot = string( thumbnailSlot );
        return true;
    }

    void UserAppearancePresetStore::collectFavorites( vector<const UserAppearancePresetRecord*>& outListPreset ) const
    {
        outListPreset.clear();
        for ( const UserAppearancePresetRecord& preset : _listPreset )
        {
            if ( preset._bFavorite )
                outListPreset.push_back( &preset );
        }
    }

    expected<string> UserAppearancePresetStore::saveToText() const
    {
        UserAppearancePresetFile file;
        file._formatVersion = static_cast<int32>( kFormat._version );
        file._listPreset    = _listPreset;
        return JSONSerializer::serialize( &file, *UserAppearancePresetFile::StaticType(), SerializeWriteParams().withIndent( 4 ) );
    }

    bool UserAppearancePresetStore::loadFromDetachedText( string_view text )
    {
        UserAppearancePresetFile file;
        // 모르는 키 · 빠진 필수 칸 · 읽지 못한 값은 키 이름과 함께 오류로 남는다.
        if ( ConfigSubsystem::readConfigJSON( file, text, "appearance presets" ) == false )
            return false;
        if ( kFormat.accept( static_cast<uint32>( file._formatVersion ), "appearance presets" ) == false )
            return false;
        _listPreset = std::move( file._listPreset );
        return true;
    }

    bool UserAppearancePresetStore::writeBytes( vector<uint8>& outBytes ) const
    {
        const expected<string> text = saveToText();
        if ( text.has_value() == false )
        {
            // 프리셋 이름은 사용자가 친 글이다 - 잘못된 UTF-8 이면 세이브를 빈 글로 덮지 않고 실패한다.
            SW_LOG_ERROR_ID( "UserAppearancePresetStore.NotWritable", "Appearance presets could not be written: %#", text.error() );
            return false;
        }
        StringUtil::assignBytes( outBytes, *text );
        return true;
    }
} // namespace sw

#include "UserAppearancePresetStore.cpp.gen.inl"
