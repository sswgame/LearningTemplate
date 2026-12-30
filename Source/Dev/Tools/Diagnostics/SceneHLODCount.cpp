#include "pch.h"

#include "Dev/Tools/Diagnostics/SceneHLODCount.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSceneHLODField{};
        template <>
        constexpr PrivateField<&SceneStreamingSubsystem::Grid::_listCell> kSceneHLODField<struct GridCells>{};
        template <>
        constexpr PrivateField<&SceneStreamingSubsystem::Grid::_pScene> kSceneHLODField<struct GridScene>{};
    } // namespace

    SceneHLODCount SceneHLODCount::count( const SceneStreamingSubsystem::Grid& grid )
    {
        SceneHLODCount     result;
        const Scene* const pScene = kSceneHLODField<GridScene>.read( grid );
        for ( const auto& pCell : kSceneHLODField<GridCells>.read( grid ) )
        {
            if ( pCell->_hlodFileID != 0 )
                ++result._total;
            const GameObject* const pProxy = pCell->_hlodObjectID != 0 && pScene != nullptr ? pScene->getObjectManager()->findGameObjectByID( pCell->_hlodObjectID ) : nullptr;
            if ( pProxy != nullptr && pProxy->isActiveSelf() )
                ++result._shown;
        }
        return result;
    }
} // namespace sw
