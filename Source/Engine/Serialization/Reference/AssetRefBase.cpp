#include "pch.h"

#include "Engine/Serialization/Reference/AssetRefBase.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIndex.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    bool AssetRefBase::isPathOfTarget( string_view path, const AssetTypeDef& type )
    {
        if ( type.isBuiltinName( path ) || type._runtimePath.matches( path ) )
            return true;
        for ( uint32 index = 0; index < type._memberTypeCount; ++index )
        {
            if ( isPathOfTarget( path, *type._ppMemberType[index] ) ) // 합 종류는 구성 종류의 경로를 받는다
                return true;
        }
        for ( uint32 index = 0; index < type._suffixCount; ++index )
        {
            if ( StringUtil::endsWith( path, type._pSuffix[index]._text, TextCase::IgnoreCase ) )
                return true;
        }
        // 팩이 선언하는 종류(카탈로그 · 게임 설정)는 매니페스트가 답한다. 접미사가 있는 나머지는 접미사로만, 접미사가 없는 엔진 설정은 경로 규칙으로 가른다.
        if ( type._bPackDeclared )
            return AssetTypeRegistry::isDeclaredAs( path, type );
        if ( type._suffixCount > 0 || type._pathRule.isEmpty() )
            return false;
        return type._pathRule.matches( path );
    }

    bool AssetRefBase::isBuiltin() const
    {
        return _pTargetType->isBuiltinName( _path ) || _pTargetType->_runtimePath.matches( _path );
    }

    bool AssetRefBase::assign( string_view text )
    {
        // 경로 글(코드의 대입 · 사람이 적은 파일)은 색인에서 정체성을 찾아 둔다 — 다시 쓰면 GUID 로 적힌다. 내장 이름은 파일이 아니라 색인에 없다.
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
        if ( target.has_value() == false )
        {
            if ( target.error().kind() == ErrorKind::InvalidArgument )
                SW_LOG_ERROR_ID( "AssetRef.InvalidGUID", "'%#' (%# asset) is %# - the reference keeps '%#'", target.error().detail(), _pTargetType->_name, target.error().message(), _path );
            else
                SW_LOG_ERROR_ID( "AssetRef.UnknownGUID", "'%#' (%# asset) is %#; the reference keeps '%#'", target.error().detail(), _pTargetType->_name, target.error().message(), _path );
            return false;
        }
        if ( target->_path.empty() == false && isPathOfTarget( target->_path, *_pTargetType ) == false )
        {
            SW_LOG_ERROR_ID( "AssetRef.WrongType", "'%#' is not a %# asset - the reference keeps '%#'", target->_path, _pTargetType->_name, _path );
            return false;
        }
        _path = std::move( target->_path );
        _key  = _path.empty() ? hashed_string{} : hashed_string( _path.c_str() );
        _guid = target->_guid;
        return true;
    }

    string AssetRefBase::toText() const
    {
        return AssetIndex::makeReferenceText( _path, _guid );
    }

    void AssetRefBase::registerSerializeHandler( SerializeContext& context )
    {
        context.registerTextHandler(
            hashed_string( kTypeName ),
            []( const void* pPointer )
        { return static_cast<const AssetRefBase*>( pPointer )->toText(); },
            []( void* pPointer, string_view stringView )
        { return static_cast<AssetRefBase*>( pPointer )->assign( stringView ); } );
    }
} // namespace sw
