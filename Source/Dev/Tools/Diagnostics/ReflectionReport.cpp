#include "pch.h"

#include "Dev/Tools/Diagnostics/ReflectionReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/pair.h"
#include "Core/Container/span.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ReflectionReport::ReflectionReport( const TypeRegistry& registry )
        : _registry{ registry }
    {
    }

    string ReflectionReport::describeType( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const TypeInfo* pType = _registry.findType( nameOrFullyQualifiedName );
        if ( pType == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "TYPE '%#' is not registered (no REFLECT, its module is not loaded, or a typo)\n", nameOrFullyQualifiedName.c_str() );
            return missing.toString();
        }

        // 부모 사슬은 기반부터 찍는다. 사슬이 고리 · 상한이 아닌데 끝 타입에 부모 이름이 남았으면 찾을 수 없는 부모다(부모가 늦게 등록된 경우가 여기서 보인다).
        const TypeInfo::Chain listChain        = pType->getTypeChain();
        const TypeInfo&       chainEnd         = *listChain[listChain.size() - 1];
        const bool            bChainCut        = listChain.isLoop() || listChain._bCapped != SW_FALSE;
        const hashed_string   unresolvedParent = bChainCut ? hashed_string{} : chainEnd._parentFullyQualifiedName;

        StringBuilder<constant::buffer::kMax8192> out;
        out.appendFormat( "TYPE %# (module %#, %# bytes%#)\n", pType->_fullyQualifiedName.c_str(),
                          pType->_moduleName.empty() ? "?" : pType->_moduleName.c_str(), static_cast<uint64>( pType->_size ),
                          pType->isAlive() ? "" : ", module unloaded" );
        if ( listChain.size() > 1 )
        {
            out.append( "  parents: " );
            const span<const TypeInfo* const> listParent( listChain.begin() + 1, listChain.size() - 1 ); // 첫 칸은 자기 자신이다
            StringUtil::appendJoined( out, listParent, " -> ", []( const TypeInfo* pParent )
            { return pParent->_fullyQualifiedName.c_str(); } );
            out.append( "\n" );
        }
        if ( unresolvedParent.empty() == false )
        {
            out.appendFormat( "  parent '%#' is not registered (not reflected, or its module is not loaded) - nothing it declares is listed\n",
                              unresolvedParent.c_str() );
        }

        for ( uint32 chainIndex = listChain.size(); chainIndex-- > 0; )
        {
            const TypeInfo& level = *listChain[chainIndex];
            out.appendFormat( "  [%#]\n", level._fullyQualifiedName.c_str() );
            for ( const PropertyInfo& prop : level._listProperty )
            {
                out.appendFormat( "    PROPERTY %# : %#", prop._name.c_str(), prop._typeName.c_str() );
                if ( prop._bIsBitField == SW_TRUE )
                    out.appendFormat( "  @byte %# mask 0x%x (bit field)", static_cast<uint64>( prop.getOffset() ), static_cast<uint32>( prop.getBitMask() ) );
                else if ( prop._pValueAccessor != nullptr )
                    out.append( "  @accessor" );
                else
                    out.appendFormat( "  @offset %#", static_cast<uint64>( prop.getOffset() ) );
                if ( prop._bIsContainer == SW_TRUE )
                {
                    out.appendFormat( "  [%# element=%#%#%#]", ReflectionNameUtil::toString( prop._container._category ), prop._container._elementTypeName.c_str(),
                                      prop._container._keyTypeName.empty() ? "" : " key=", prop._container._keyTypeName.c_str() );
                }
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::HasMinRange ) )
                    out.appendFormat( "  Min=%#", prop._metadata->_minRange );
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::HasMaxRange ) )
                    out.appendFormat( "  Max=%#", prop._metadata->_maxRange );
                if ( prop._metadata->_maxCount != 0 )
                    out.appendFormat( "  MaxCount=%#", prop._metadata->_maxCount );
                // 경계 비트는 위에서 값으로 적었다
                uint32 remaining = static_cast<uint32>(
                    EnumUtil::clearFlag( prop._metadata->_flags, EnumUtil::setFlag( PropertyMetadataFlag::HasMinRange, PropertyMetadataFlag::HasMaxRange ) ) );
                for ( uint32 flag = 1u; remaining != 0; flag <<= 1 )
                {
                    if ( ( remaining & flag ) == 0 )
                        continue;
                    remaining &= ~flag;
                    out.appendFormat( "  [%#]", EnumNameCache::getEnumName( static_cast<PropertyMetadataFlag>( flag ) ) );
                }
                for ( const hashed_string& alias : prop._listAlias )
                {
                    out.appendFormat( "  alias=%#", alias.c_str() );
                }
                out.append( "\n" );
            }
            for ( const FunctionInfo& method : level._listMethod )
            {
                out.appendFormat( "    FUNCTION %#(", method._name.c_str() );
                appendParameterList( out, method._listParameter );
                out.appendFormat( ") -> %#\n", method._returnTypeName.empty() ? "void" : method._returnTypeName.c_str() );
            }
            for ( const EventInfo& event : level._listEvent )
            {
                out.appendFormat( "    EVENT %#(", event._name.c_str() );
                appendParameterList( out, event._listParameter );
                out.append( ")\n" );
            }
        }
        return out.toString();
    }

    string ReflectionReport::describeEnum( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const EnumInfo* pEnum = _registry.findEnum( nameOrFullyQualifiedName );
        if ( pEnum == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "ENUM '%#' is not registered (no ENUM(), its module is not loaded, or a typo)\n", nameOrFullyQualifiedName.c_str() );
            return missing.toString();
        }

        StringBuilder<constant::buffer::kMax4096> out;
        out.appendFormat( "ENUM %# (module %#, %# bytes, %#%#)\n", pEnum->_fullyQualifiedName.c_str(),
                          pEnum->_moduleName.empty() ? "?" : pEnum->_moduleName.c_str(), static_cast<uint32>( pEnum->_size ),
                          pEnum->_bIsSigned != SW_FALSE ? "signed" : "unsigned", pEnum->_bIsBitFlag != SW_FALSE ? ", Flags" : "" );
        // 값 순으로 정렬한다. 이름은 밀집 해시라 등록 순서가 남지 않는다.
        vector<pair<int64, const utf8*>> listEntry;
        for ( const auto& [value, name] : pEnum->_mapValueToName )
        {
            listEntry.emplace_back( value, name.toString().data() ); // 열거자 None 은 빈 이름이라 표시 글로
        }
        VectorUtil::sort( listEntry, []( const auto& lhs, const auto& rhs )
        { return lhs.first < rhs.first; } );
        for ( const auto& [value, pName] : listEntry )
        {
            out.appendFormat( "  %# = %#\n", pName, value );
        }
        if ( pEnum->_bHasInvalid != SW_FALSE )
            out.appendFormat( "  (Invalid = %#)\n", pEnum->_invalidValue );
        if ( pEnum->_bHasCount != SW_FALSE )
            out.appendFormat( "  (Count = %#)\n", pEnum->_countValue );
        return out.toString();
    }
} // namespace sw
