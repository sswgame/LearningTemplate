#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Core/Registry/RegistrationList.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct DevEntryExtensionInternal
        {
            /** @brief 짝 클래스 @p extensionType 의 줄입니다. 짝 클래스가 아니면 nullptr 입니다. */
            static const DevEntryExtensionRegistration* findExtension( const TypeInfo& extensionType )
            {
                for ( const DevEntryExtensionRegistration* pRegistration : getExtensions().getItems() )
                {
                    if ( pRegistration->_pFindExtensionType() == &extensionType )
                        return pRegistration;
                }
                return nullptr;
            }

            /** @brief 짝 클래스 줄 목록입니다(올린 순서, 이름 없음 — 짝은 형식 정보로 가른다). */
            static SW_DEFINE_REGISTRY( getExtensions, RegistrationList<const DevEntryExtensionRegistration> )
        };
    } // namespace

    Subscription DevEntryExtensionRegistration::subscribe( const DevEntryExtensionRegistration* pRegistration )
    {
        const auto isComplete = []( const DevEntryExtensionRegistration& registration )
        { return registration._pFindExtensionType != nullptr && registration._pFindTargetType != nullptr && registration._pCall != nullptr; };
        if ( RegistrationUtil::validateUnnamed( pRegistration, "Dev entry extension", isComplete ) == false )
            return {};
        return DevEntryExtensionInternal::getExtensions().subscribe( pRegistration, "Dev entry extension" );
    }

    const TypeInfo* DevEntryExtensionRegistration::findTargetType( const TypeInfo& declaringType )
    {
        const DevEntryExtensionRegistration* const pExtension = DevEntryExtensionInternal::findExtension( declaringType );
        return pExtension != nullptr ? pExtension->_pFindTargetType() : &declaringType;
    }

    void DevEntryExtensionRegistration::collectExtensionTypes( const TypeInfo& objectType, vector<const TypeInfo*>& outListType )
    {
        outListType.clear();
        for ( const DevEntryExtensionRegistration* pRegistration : DevEntryExtensionInternal::getExtensions().getItems() )
        {
            const TypeInfo* const pExtensionType = pRegistration->_pFindExtensionType();
            if ( pExtensionType != nullptr && objectType.isDerivedFrom( pRegistration->_pFindTargetType() ) ) // 내려간 대상(nullptr)은 거짓이다
                outListType.push_back( pExtensionType );
        }
    }

    ReflectCallResult DevEntryExtensionRegistration::callWithText( const TypeInfo& declaringType, const FunctionInfo& function, void* pInstance, const vector<string>& listArgumentText,
                                                                   ReflectedValue* pOutResult, size_t firstArgument )
    {
        const DevEntryExtensionRegistration* const pExtension = DevEntryExtensionInternal::findExtension( declaringType );
        if ( pExtension == nullptr || function._metadata->hasFlag( FunctionMetadataFlag::Static ) )
            return ReflectionInvoke::callWithText( function, pInstance, listArgumentText, pOutResult, firstArgument );
        if ( pInstance == nullptr )
            return ReflectCallResult::NullInstance;
        return pExtension->_pCall( function, pInstance, listArgumentText, pOutResult, firstArgument );
    }
} // namespace sw
