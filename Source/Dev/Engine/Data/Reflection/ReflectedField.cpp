#include "pch.h"

#include "Dev/Engine/Data/Reflection/ReflectedField.h"

#include "Core/Log/FatalFormat.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    SW_DEFINE_REGISTRY( ReflectedFieldEntry::getEntries, RegistrationList<const ReflectedFieldEntry> )

    Subscription ReflectedFieldEntry::subscribe( const ReflectedFieldEntry* pEntry )
    {
        // 이름은 주지 않는다 — 다른 형식의 칸 이름은 겹칠 수 있고, 같은 칸을 두 파일이 읽어도 된다
        return getEntries().subscribe( pEntry, "Reflected field" );
    }

    void ReflectedFieldEntry::resolveAll()
    {
        for ( const ReflectedFieldEntry* pEntry : getEntries().getItems() )
        {
            const string mismatch = pEntry->describeTypeMismatch();
            if ( mismatch.empty() == false )
                FatalFormat::reportFatalError( "ReflectedField: %#", mismatch.c_str() );
        }
    }

    string ReflectedFieldEntry::describeTypeMismatch() const
    {
        const TypeInfo&           type         = *_pFindType();
        const PropertyInfo&       property     = type.requireCodeProperty( hashed_string( _pName ) );
        const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findCanonicalBuiltinIndex( property._typeName );
        const bool                bComparable  = builtinIndex != ReflectBuiltinIndex::kNone && property._bIsBitField == false;
        if ( bComparable == false || builtinIndex == _builtinIndex )
            return {};
        StringBuilder<> text;
        text.appendFormat( "%#::%# 은 %# 인데 상수가 다른 형식으로 읽는다", type._name.c_str(), _pName, property._typeName.c_str() );
        return text.toString();
    }
} // namespace sw
