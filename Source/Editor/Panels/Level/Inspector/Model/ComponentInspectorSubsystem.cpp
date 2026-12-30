#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    ComponentInspectorSubsystem::ComponentInspectorSubsystem()
        : _listEntry{}
        , _mapTypeInspector{}
        , _syncedGeneration{ kNotSynced }
        , _cacheTypeGeneration{ 0 }
    {
    }

    ComponentInspectorSubsystem::~ComponentInspectorSubsystem() = default;

    IComponentInspector* ComponentInspectorSubsystem::find( string_view typeName ) const
    {
        const Entry* pEntry = VectorUtil::findBy<&Entry::_typeName>( _listEntry, hashed_string( typeName ) );
        return pEntry != nullptr ? pEntry->_pInstance.get() : nullptr;
    }

    const ComponentInspectorSet& ComponentInspectorSubsystem::getOrCreateInspectorsForType( const TypeInfo& type )
    {
        // 모듈 리로드는 TypeInfo 주소를 바꾼다 — 레지스트리 세대가 바뀌면 타입별 목록을 버린다. 확장 목록이 바뀌면 `resetTypeCache` 가 버린다.
        const uint32 typeGeneration = TypeRegistry::getGeneration();
        if ( typeGeneration != _cacheTypeGeneration )
            resetTypeCache( typeGeneration );
        const auto iter = _mapTypeInspector.find( &type );
        if ( iter != _mapTypeInspector.end() )
            return iter->second;

        ComponentInspectorSet inspectorSet{};
        for ( const TypeInfo* pType : type.getTypeChain() )
        {
            IComponentInspector* pInspector = find( pType->_name.c_str() );
            if ( pInspector == nullptr )
                continue;
            inspectorSet._listInspector.push_back( pInspector );
            for ( const PropertyInfo& prop : pType->getProperties( TypeInfo::Scope::Own ) )
            {
                if ( prop._metadata->getEditor()._inspector == PropertyEditorMetadata::InspectorMode::Custom )
                    inspectorSet._listDrawnProperty.push_back( prop._name );
            }
        }
        VectorUtil::reverse( inspectorSet._listInspector ); // 사슬은 파생 → 기반이다. 확장은 기반 → 파생으로 그린다
        return _mapTypeInspector.emplace( &type, std::move( inspectorSet ) ).first->second;
    }

    void ComponentInspectorSubsystem::resetTypeCache( uint32 typeGeneration )
    {
        _mapTypeInspector.clear();
        _cacheTypeGeneration = typeGeneration;
    }

    void ComponentInspectorSubsystem::registerDefaults()
    {
        _syncedGeneration = kNotSynced;
        syncWithRegistry();
    }

    void ComponentInspectorSubsystem::syncWithRegistry()
    {
        using InspectorRegistry                     = NamedEntryRegistry<EditorInspectorRegistration>;
        const EditorExtensionRegistrationList& list = InspectorRegistry::getList();
        if ( list.getGeneration() == _syncedGeneration )
            return;
        _syncedGeneration = list.getGeneration();
        resetTypeCache( _cacheTypeGeneration ); // 아래에서 확장을 지우고 만든다

        // 1) 등록 목록에서 사라진 줄의 확장을 지운다
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return InspectorRegistry::find( entry._pRegistration->_pID ) != entry._pRegistration; } );
        // 2) 새 줄은 만든다 — 같은 타입의 확장이 이미 있으면 거절하고 알린다
        for ( uint32 index = 0; index < InspectorRegistry::getCount(); ++index )
        {
            const EditorInspectorRegistration& registration = InspectorRegistry::getAt( index );
            if ( VectorUtil::findBy<&Entry::_pRegistration>( _listEntry, &registration ) != nullptr )
                continue;
            const utf8* pTypeName = registration._pGetComponentType()->_name.c_str();
            if ( find( pTypeName ) != nullptr )
            {
                // Reject: Godot `EditorInspectorPlugin` 처럼 먼저 것을 둔다. 둘째 인스펙터가 빠져도 그 타입은 기본 속성 표로 보인다.
                RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, "Component inspector", pTypeName, nullptr, DuplicateNamePolicy::Reject );
                continue;
            }
            Entry entry{};
            entry._typeName      = hashed_string( pTypeName );
            entry._pInstance     = registration._pCreate();
            entry._pRegistration = &registration;
            _listEntry.push_back( std::move( entry ) );
        }
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorInspectorRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )

    SW_EDITOR_SUBSYSTEM( ComponentInspectorSubsystem );
} // namespace sw::editor
