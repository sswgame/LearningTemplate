#include "pch.h"

#include "Editor/Panels/Level/Fog/Model/VolumetricFogViewModel.h"

#include "Core/Log/Logger.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Client/Render/RenderDiagnosticsVariables.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    VolumetricFogSeverity VolumetricFogViewModel::getSeverity( FogVolumeState state )
    {
        switch ( state )
        {
            case FogVolumeState::NoFog:
            case FogVolumeState::Disabled:
            case FogVolumeState::Underwater:
                return VolumetricFogSeverity::Neutral;
            case FogVolumeState::NoDevice:
            case FogVolumeState::MissingPipeline:
            case FogVolumeState::BufferFailed:
                return VolumetricFogSeverity::Problem;
            case FogVolumeState::Active:
                return VolumetricFogSeverity::Active;
        }
        return VolumetricFogSeverity::Problem;
    }

    void VolumetricFogViewModel::gather( VolumetricFogViewState& outState ) const
    {
        outState._volumeState = FrameFog::getLastMainVolumeState();
        outState._debugView   = getEnumName( static_cast<FogDebugView>( gv_fogDebugView ) );
        outState._slice       = gv_fogDebugSlice;
        outState._fogObjectID = 0;
        outState._fogObjectName.clear();

        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        GameObject* pFog = nullptr;
        // 공유 잠금 안의 콜백이라 찾기만 한다.
        pManager->forEachComponentOfType<FogComponent>( DevSceneIterationAccess::getKey(), [&pFog]( FogComponent* pComponent )
        {
            if ( pFog == nullptr )
                pFog = &pComponent->getOwner();
        } );
        if ( pFog == nullptr )
            return;
        outState._fogObjectID   = pFog->getObjectID();
        outState._fogObjectName = pFog->getName().c_str();
    }

    void VolumetricFogViewModel::setDebugView( FogDebugView view )
    {
        gv_fogDebugView = view;
    }

    void VolumetricFogViewModel::setSlice( int32 slice )
    {
        if ( gv_fogDebugSlice.trySet( slice ) == false )
            SW_LOG_WARNING_ID( "VolumetricFogPanel.VariableNotSet", "The fog debug slice did not take %#", slice );
    }

    void VolumetricFogViewModel::selectFogObject( uint64 objectID )
    {
        GameObject* pFog = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFog != nullptr )
            editor::EditorFocusUtil::getMainSceneSelection().selectObject( pFog );
    }
} // namespace sw::editor
