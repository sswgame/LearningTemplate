#include "pch.h"

#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    void TypeNameMap::registerTraits( const string& canonical, const BuiltinTypeTraits& traits )
    {
        _mapTraits.insert_or_assign( canonical, traits );
    }

    const BuiltinTypeTraits* TypeNameMap::findTraits( const string& canonical ) const
    {
        const auto it = _mapTraits.find( canonical );
        return it != _mapTraits.end() ? &it->second : nullptr;
    }

    void TypeNameMap::addKey( const string& key, const string& canonical )
    {
        if ( key.empty() )
            return;
        _mapAliasToCanonical.insert_or_assign( key, canonical );
    }

    void TypeNameMap::registerEntry( const string& canonical, const string& nameSpace,
                                     const vector<string>& aliases )
    {
        if ( canonical.empty() )
            return;

        addKey( canonical, canonical );
        if ( nameSpace.empty() == false )
            addKey( TypeSpelling::joinScope( nameSpace, canonical ), canonical );

        for ( const string& alias : aliases )
        {
            addKey( alias, canonical );
            if ( nameSpace.empty() == false )
                addKey( TypeSpelling::joinScope( nameSpace, alias ), canonical );
        }
    }

    string_view TypeNameMap::stripDecorations( string_view spelling ) const
    {
        spelling = StringUtil::trim( spelling );

        bool bStripped{ true };
        while ( bStripped && spelling.empty() == false )
        {
            bStripped = false;
            for ( const string& prefix : _listStripPrefix )
            {
                if ( StringUtil::startsWith( spelling, prefix ) )
                {
                    spelling.remove_prefix( prefix.size() );
                    spelling  = StringUtil::trim( spelling );
                    bStripped = true;
                }
            }
        }

        while ( spelling.empty() == false && spelling.back() == '&' )
        {
            spelling.remove_suffix( 1 );
            spelling = StringUtil::trim( spelling );
        }
        return spelling;
    }

    bool TypeNameMap::isKnown( const string& clangSpelling ) const
    {
        string_view key = stripDecorations( clangSpelling );
        // 이종 조회는 `ContainerUtil::find` 로 연다(자체 unordered_map 의 멤버 find 는 키로 바뀌는 인자만 받는다)
        if ( ContainerUtil::contains( _mapAliasToCanonical, key ) )
            return true;
        if ( StringUtil::startsWith( key, TypeSpelling::kEngineScopePrefix ) )
            key = key.substr( TypeSpelling::kEngineScopePrefix.size() );
        return ContainerUtil::contains( _mapAliasToCanonical, key );
    }

    string TypeNameMap::normalize( const string& clangSpelling ) const
    {
        // 반환 대상은 이 하나다. 이름 있는 반환 객체가 여럿이면 NRVO 가 걸리지 않아
        // 재귀 호출마다 string 이 복사된다(이 함수는 템플릿 인자마다 자기를 다시 부른다).
        string result( stripDecorations( clangSpelling ) );
        if ( result.empty() )
            return result;

        // 1) std::__cxx11:: 인라인 네임스페이스 제거 (Linux Clang libstdc++ 대응)
        constexpr string_view kCxx11Prefix = "std::__cxx11::";
        if ( StringUtil::startsWith( result, kCxx11Prefix ) )
        {
            StringBuilder<constant::buffer::kMax256> stripped;
            stripped.appendFormat( "std::%#", string_view( result ).substr( kCxx11Prefix.size() ) );
            result = stripped.toString();
        }

        // 2) 템플릿 타입(예: map<K, V>, vector<T>)이면 재귀적으로 정규화
        const size_t openAngle             = result.find( '<' );
        const size_t closeAngle            = result.rfind( '>' );
        const bool   bHasTemplateArguments = openAngle != string::npos && closeAngle != string::npos && openAngle < closeAngle;
        if ( bHasTemplateArguments )
        {
            const string stem  = string{ StringUtil::trim( string_view{ result }.substr( 0, openAngle ) ) };
            const string inner = string{ StringUtil::trim( string_view{ result }.substr( openAngle + 1, closeAngle - openAngle - 1 ) ) };

            vector<string> listArgument = TypeSpelling::splitCommaRespectingAngles( inner );
            for ( string& argument : listArgument )
            {
                argument = normalize( argument );
            }
            return TypeSpelling::joinTemplate( normalize( stem ), listArgument );
        }

        // 3) 사전(ReflectBuiltins 등)에서 직접 일치 확인
        const auto it = _mapAliasToCanonical.find( result );
        if ( it != _mapAliasToCanonical.end() )
        {
            result = it->second;
            return result;
        }

        // 4) sw:: 로 시작하면 엔진 타입이다. libclang 16 미만(리눅스 CI)은 한정 없이 적은 타입도 FQN(`sw::editor::Foo`)으로 내보내고,
        //    16 이상은 적힌 그대로(`Foo`)다. 런타임은 FQN 과 짧은 이름만 찾으므로 하위 네임스페이스가 남으면(`editor::Foo`) 잎 이름으로 맞춘다.
        if ( StringUtil::startsWith( result, TypeSpelling::kEngineScopePrefix ) )
        {
            result                = result.substr( TypeSpelling::kEngineScopePrefix.size() );
            const auto itStripped = _mapAliasToCanonical.find( result );
            if ( itStripped != _mapAliasToCanonical.end() )
                result = itStripped->second;
            else
                result = string{ TypeSpelling::scopeLeaf( result ) };
            return result;
        }

        // 5) 마지막으로 scopeLeaf 로 다시 찾는다
        const string_view bare = TypeSpelling::scopeLeaf( result );
        if ( bare != result )
        {
            const auto itBare = ContainerUtil::find( _mapAliasToCanonical, bare );
            if ( itBare != _mapAliasToCanonical.end() )
                result = itBare->second;
        }

        return result;
    }

    void ContainerTypeMap::registerRule( const ContainerTypeRule& rule )
    {
        _listRule.push_back( rule );
    }

    const ContainerTypeRule* ContainerTypeMap::findByMatch( const string_view match ) const
    {
        for ( const ContainerTypeRule& rule : _listRule )
        {
            if ( string_view{ rule._match } == match )
                return &rule;
        }
        return nullptr;
    }

    const ContainerTypeRule* ContainerTypeMap::findByWrapperStem( const string_view wrapperStem ) const
    {
        for ( const ContainerTypeRule& rule : _listRule )
        {
            if ( string_view{ rule._type } == wrapperStem )
                return &rule;
        }
        return nullptr;
    }

    const ContainerTypeRule* ContainerTypeMap::match( const string_view clangTypeSpelling, const TypeNameMap& typeNameMap ) const
    {
        // 바깥 템플릿 이름(`sw::unordered_map<K, V>` → "unordered_map")이 규칙과 같아야 맞는다. 표기 어디에든 규칙 이름이 들어 있으면 맞다고 보면
        // `TextureAsset` · `Offset2D` 에 set, `Bitmap` 에 map, `Playlist` 에 list 가 들어 있어 그 프로퍼티가 `SetWrapper` · `MapWrapper` 로 나가
        // 생성 파일 안에서 빌드가 깨진다(컨테이너 원소 타입도 같다).
        const string_view spelling = typeNameMap.stripDecorations( clangTypeSpelling );
        const size_t      open     = spelling.find( '<' );
        if ( open == string_view::npos )
            return nullptr;
        const string_view templateName = TypeSpelling::scopeLeaf( spelling.substr( 0, open ) );
        return templateName.empty() ? nullptr : findByMatch( templateName );
    }
} // namespace sw

namespace sw
{
    BuiltinTypeTraits::BuiltinTypeTraits()
        : _listMember{}
        , _layout{ ReflectBuiltinLayout::None }
        , _roles{ ReflectBuiltinRole::None }
        , _bPacked{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    vector<string> TypeSpelling::splitCommaRespectingAngles( string_view inner )
    {
        return StringUtil::splitToStrings( inner, ",", { ._bTrim = true, ._bDropEmpty = true, ._bracketPairs = "<>()" } );
    }

    string TypeSpelling::joinScope( const string_view outer, const string_view leaf )
    {
        const string_view delimiter = constant::reflection::kScopeDelimiter;
        string            joined;
        joined.reserve( outer.size() + delimiter.size() + leaf.size() );
        joined.append( outer.data(), outer.size() );
        joined.append( delimiter.data(), delimiter.size() );
        joined.append( leaf.data(), leaf.size() );
        return joined;
    }

    string TypeSpelling::joinTemplate( const string_view stem, const vector<string>& listArgument )
    {
        const string arguments = StringUtil::join( listArgument, ", " );
        string       joined;
        joined.reserve( stem.size() + arguments.size() + 2 );
        joined.append( stem.data(), stem.size() );
        joined.push_back( '<' );
        joined.append( arguments.data(), arguments.size() );
        joined.push_back( '>' );
        return joined;
    }

    string_view TypeSpelling::splitLastScope( const string_view name, string_view& outOuter )
    {
        const string_view delimiter = constant::reflection::kScopeDelimiter;
        const size_t      separator = name.rfind( delimiter );
        if ( separator == string_view::npos )
        {
            outOuter = {};
            return name;
        }
        outOuter = name.substr( 0, separator );
        return name.substr( separator + delimiter.size() );
    }

    vector<string_view> TypeSpelling::splitScopes( string_view name )
    {
        vector<string_view> listPart;
        const string_view   delimiter = constant::reflection::kScopeDelimiter;
        for ( size_t separator = name.find( delimiter ); separator != string_view::npos; separator = name.find( delimiter ) )
        {
            listPart.push_back( name.substr( 0, separator ) );
            name.remove_prefix( separator + delimiter.size() );
        }
        listPart.push_back( name );
        return listPart;
    }

    bool TypeSpelling::isScopedIdentifier( const string_view name )
    {
        for ( const string_view part : splitScopes( name ) )
        {
            if ( StringUtil::isIdentifier( part ) == false )
                return false;
        }
        return true;
    }
} // namespace sw
