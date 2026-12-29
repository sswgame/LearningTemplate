#include "pch.h"

#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    namespace
    {
        struct EditorExtensionHostSubsystemInternal
        {
            using SubsystemRegistry = NamedEntryRegistry<EditorSubsystemRegistration>;

            /** @brief 모듈 @p moduleName 이 지금 올려 둔 줄입니다(등록 순서). 모듈이 내려갔으면 빕니다. */
            static vector<const EditorSubsystemRegistration*> collectRegistrations( string_view moduleName )
            {
                vector<const EditorSubsystemRegistration*> listRegistration;
                for ( uint32 index = 0; index < SubsystemRegistry::getCount(); ++index )
                {
                    const EditorSubsystemRegistration& registration = SubsystemRegistry::getAt( index );
                    if ( moduleName == registration._pModuleName )
                        listRegistration.push_back( &registration );
                }
                return listRegistration;
            }
        };
    } // namespace

    EditorExtensionHostSubsystem::EditorExtensionHostSubsystem( SubsystemCollection& scope )
        : _scope{ scope }
        , _listMounted{}
        , _syncedGeneration{ 0 }
    {
    }

    EditorExtensionHostSubsystem::~EditorExtensionHostSubsystem() = default;

    void EditorExtensionHostSubsystem::shutdownSubsystem()
    {
        _listMounted.clear();
        _syncedGeneration = 0; // 다음 sync 가 다시 만든다
    }

    void EditorExtensionHostSubsystem::syncWithRegistry()
    {
        using Internal          = EditorExtensionHostSubsystemInternal;
        using SubsystemRegistry = Internal::SubsystemRegistry;
        const uint32 generation = SubsystemRegistry::getList().getGeneration();
        if ( generation == _syncedGeneration )
            return;
        _syncedGeneration = generation;

        // 1) 줄이 바뀌거나 사라진 모듈의 범위를 매단 역순으로 걷는다(모듈을 내리기 전 — 줄이 빠진 그 자리에서 불린다)
        for ( size_t index = _listMounted.size(); index-- > 0; )
        {
            if ( Internal::collectRegistrations( _listMounted[index]._name ) == _listMounted[index]._listRegistration )
                continue;
            _scope.unmountChildScope( _listMounted[index]._name );
            VectorUtil::removeAt( _listMounted, index );
        }
        // 2) 새 모듈은 범위를 매달아 초기화한다. 에디터 모듈의 줄은 셸이 에디터 범위에 바로 넣었다(`ImGuiEditor::initializeEditorScope`).
        for ( uint32 index = 0; index < SubsystemRegistry::getCount(); ++index )
        {
            const string_view moduleName{ SubsystemRegistry::getAt( index )._pModuleName };
            if ( moduleName == string_view{ SW_GAME_AUTO_REGISTER_MODULE } || VectorUtil::containsBy<&MountedModule::_name>( _listMounted, moduleName ) )
                continue;
            _listMounted.push_back( MountedModule{ string{ moduleName }, Internal::collectRegistrations( moduleName ) } );
            SubsystemCollection& moduleScope = _scope.mountChildScope( moduleName );
            EditorSubsystemRegistration::addModuleSubsystems( moduleScope, moduleName );
            if ( moduleScope.initializeAll( EngineSubsystemHost::kClient ) )
                continue;
            SW_LOG_ERROR_ID( "EditorExtensionHostSubsystem.ExtensionEditorSubsystemFailed", "Editor subsystems of extension module '%#' did not all initialize: %#", moduleName, moduleScope.getError() );
            _scope.unmountChildScope( moduleName );
        }
    }

    SW_EDITOR_SUBSYSTEM( EditorExtensionHostSubsystem, []( SubsystemCollection& scope )
    { (void)scope.emplaceSubsystem<EditorExtensionHostSubsystem>( scope ); } );
} // namespace sw::editor
