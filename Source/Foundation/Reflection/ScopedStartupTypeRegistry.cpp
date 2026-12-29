#include "pch.h"

#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

#include "Core/Log/FatalFormat.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/DescAutoRegister.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 아직 걷히지 않은 등록자 사슬에서 이름이 @p structFullyQualifiedName 인 서술자입니다. 없으면 멈춥니다. */
        const TypeDesc& getPendingTypeDesc( const hashed_string& structFullyQualifiedName )
        {
            for ( const TypeAutoRegister* pAutoRegister = TypeAutoRegister::getChain().getHead(); pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
            {
                const TypeDesc& desc = pAutoRegister->_pGetDesc();
                if ( structFullyQualifiedName.view() == desc._pFullyQualifiedName )
                    return desc;
            }
            FatalFormat::reportFatalError( "%# has no pending type registrar - it cannot be read before the type registry is bound", structFullyQualifiedName.c_str() );
        }
    } // namespace

    ScopedStartupTypeRegistry::ScopedStartupTypeRegistry( const std::initializer_list<hashed_string> listStructFullyQualifiedName )
        : _typeRegistry{}
    {
        SubsystemSlot& slot = SubsystemSlotOf<TypeRegistry>::getSlot();
        if ( slot._pBound != nullptr )
            return;
        _typeRegistry = make_unique<TypeRegistry>();
        slot._pBound  = _typeRegistry.get(); // 등록이 칸 형식의 별칭을 묶인 표에 묻는다 — 먼저 묶고 내장 형식부터 올린다
        for ( const TypeAutoRegister* pAutoRegister = TypeAutoRegister::getChain().getHead(); pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
        {
            const TypeDesc& desc = pAutoRegister->_pGetDesc();
            if ( EnumUtil::hasAnyFlag( desc._flags, TypeDescFlag::Primitive ) )
                _typeRegistry->registerType( desc );
        }
        for ( const hashed_string& structFullyQualifiedName : listStructFullyQualifiedName )
        {
            _typeRegistry->registerType( getPendingTypeDesc( structFullyQualifiedName ) );
        }
    }

    ScopedStartupTypeRegistry::~ScopedStartupTypeRegistry()
    {
        if ( _typeRegistry != nullptr )
            SubsystemSlotOf<TypeRegistry>::getSlot()._pBound = nullptr;
    }
} // namespace sw
