#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridFavorites.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPaths.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    string PropertyGridFavorites::makeKey( string_view typeName, string_view propertyName )
    {
        string key{ typeName };
        key += '.';
        key += propertyName;
        return key;
    }

    bool PropertyGridFavorites::contains( string_view key ) const
    {
        return _uniqueKey.count( key ) > 0;
    }

    bool PropertyGridFavorites::add( string_view key )
    {
        if ( key.empty() || contains( key ) )
            return false;
        return _uniqueKey.insert( string{ key } ).second;
    }

    bool PropertyGridFavorites::remove( string_view key )
    {
        const auto it = _uniqueKey.find( key ); // 글 키 지우기(`erase( key )`)의 이종 판은 std 에서 C++23 이라 찾아서 지운다
        if ( it == _uniqueKey.end() )
            return false;
        _uniqueKey.erase( it );
        return true;
    }

    bool PropertyGridFavorites::toggle( string_view key )
    {
        if ( remove( key ) )
            return false;
        return add( key );
    }

    bool PropertyGridFavorites::hasAnyForType( string_view typeName ) const
    {
        // 인스펙터가 컴포넌트마다 프레임마다 묻는다(`hasAnyForTypeOrBase`) — 접두 글을 힙에 짓지 않는다(`containsMethod` 와 같다).
        StringBuilder<constant::buffer::kMax512> prefix;
        prefix.appendFormat( "%#.", typeName );
        const auto it = _uniqueKey.lower_bound( prefix.view() );
        return it != _uniqueKey.end() && string_view{ *it }.substr( 0, prefix.view().size() ) == prefix.view();
    }

    string PropertyGridFavorites::makePropertyKey( const TypeInfo& type, const PropertyInfo& prop )
    {
        const TypeInfo* pDeclaring = &type;
        for ( const TypeInfo* pType : type.getTypeChain() )
        {
            if ( pType->findProperty( prop._name, TypeInfo::Scope::Own ) != nullptr )
            {
                pDeclaring = pType;
                break;
            }
        }
        return makeKey( pDeclaring->_name.c_str(), prop._name.c_str() );
    }

    namespace
    {
        struct PropertyGridFavoritesInternal
        {
            /** @brief 그 이름의 메서드를 처음 선언한 타입입니다(@p type 부터 기반 쪽으로). */
            static const TypeInfo* findMethodOwner( const TypeInfo& type, const FunctionInfo& method )
            {
                for ( const TypeInfo* pType : type.getTypeChain() )
                {
                    if ( pType->findMethod( method._hashName, TypeInfo::Scope::Own ) != nullptr )
                        return pType;
                }
                return &type;
            }
        };
    } // namespace

    string PropertyGridFavorites::makeMethodKey( const TypeInfo& type, const FunctionInfo& method )
    {
        return makeKey( PropertyGridFavoritesInternal::findMethodOwner( type, method )->_name.c_str(), method._name );
    }

    bool PropertyGridFavorites::containsMethod( const TypeInfo& type, const FunctionInfo& method ) const
    {
        // StringBuilder 는 스택 칸이 모자라면 힙으로 넘어가 글이 잘리지 않는다(잘린 키가 다른 키와 맞는 일이 없다).
        StringBuilder<constant::buffer::kMax512> key;
        key.appendFormat( "%#.%#", PropertyGridFavoritesInternal::findMethodOwner( type, method )->_name.c_str(), method._name.c_str() );
        return contains( key.view() );
    }

    bool PropertyGridFavorites::hasAnyForTypeOrBase( const TypeInfo& type ) const
    {
        for ( const TypeInfo* pType : type.getTypeChain() )
        {
            if ( hasAnyForType( pType->_name.c_str() ) )
                return true;
        }
        return false;
    }

    string PropertyGridFavorites::toText() const
    {
        string text;
        for ( const string& key : _uniqueKey )
        {
            text += key;
            text += '\n';
        }
        return text;
    }

    void PropertyGridFavorites::fromText( string_view text )
    {
        _uniqueKey.clear();
        for ( const string_view line : StringUtil::split( text, "\n", StringUtil::kSplitTrimDropEmpty ) )
        {
            (void)add( line ); // 중복은 add 가 거른다
        }
    }

    bool PropertyGridFavorites::loadFromFile( const AbsolutePath& filePath )
    {
        _uniqueKey.clear();
        if ( filePath.empty() )
            return false;
        string text;
        if ( FileUtil::readOptionalTextFile( filePath, text ) != ReadResult::Read )
            return false; // 없으면 처음이다, 못 읽었으면 readOptionalTextFile 이 오류로 남겼다
        fromText( text );
        return true;
    }

    bool PropertyGridFavorites::saveToFile( const AbsolutePath& filePath ) const
    {
        if ( filePath.empty() )
            return false;
        if ( FileUtil::writeFile( filePath, toText() ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "PropertyGridFavorites.CouldNotSave", "Inspector favorites could not be saved to %#", string( filePath.str() ).c_str() );
            return false;
        }
        return true;
    }

    AbsolutePath PropertyGridFavorites::getFilePath() const
    {
        return EditorPaths::resolveEditorStateFile( _pFileName );
    }
} // namespace sw::editor
