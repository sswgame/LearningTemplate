/**
 * @file PropertyHandle.cpp
 * @brief (선언 타입, 색인, 세대) 프로퍼티 참조의 만들기와 풀기입니다.
 */
#include "pch.h"

#include "Foundation/Reflection/PropertyHandle.h"

#include "Core/ReflectionSchema/ReflectionConstants.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    PropertyHandle PropertyHandle::of( const TypeInfo& type, const PropertyInfo& property )
    {
        for ( const TypeInfo* pLevel : type.getTypeChain() )
        {
            const TypeInfo&             declaring = *pLevel;
            const vector<PropertyInfo>& list      = declaring._listProperty;
            const bool                  bInList   = list.empty() == false && list.data() <= &property && &property < list.data() + list.size();
            if ( bInList )
                return PropertyHandle{ &declaring, static_cast<uint32>( &property - list.data() ), declaring._contentGeneration };
        }
        FatalFormat::reportFatalError( "PropertyHandle: property '%#' is not declared by %# or its bases", property._name.c_str(), type._fullyQualifiedName.c_str() );
        return PropertyHandle{};
    }

    const PropertyInfo* PropertyHandle::find() const
    {
        const bool bStale = _pType == nullptr || _pType->isAlive() == false || _pType->_contentGeneration != _generation || _index >= _pType->_listProperty.size();
        return bStale ? nullptr : &_pType->_listProperty[_index];
    }

    const PropertyInfo& PropertyHandle::get() const
    {
        const PropertyInfo* pProperty = find();
        if ( pProperty == nullptr )
        {
            FatalFormat::reportFatalError( "PropertyHandle: the declaring type %# was unloaded or registered again - the property reference is stale",
                                           _pType != nullptr ? _pType->_fullyQualifiedName.c_str() : "(none)" );
        }
        return *pProperty;
    }
} // namespace sw
