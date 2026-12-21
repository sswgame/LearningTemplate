/**
 * @file MeshModifierRegistry.cpp
 * @brief 메시 모디파이어 등록 목록을 구현합니다. 목록은 `RegistrationList`(id = 이름, (카테고리 순서 없음) id 사전순)입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 지금 올라 있는 모디파이어 등록의 목록을 듭니다. 등록자는 이 서브시스템이 선 뒤에 붙는다(`engine::registerModuleTypes`). */
        class MeshModifierRegistrySubsystem final : public Subsystem
        {
        public:
            RegistrationList<MeshModifierRegistration> _listRegistration;

            SW_SUBSYSTEM_NAME( "MeshModifierRegistrySubsystem" );

            MeshModifierRegistrySubsystem()
                : _listRegistration{ "MeshModifierRegistry", RegistrationOrder::ByOrderThenName }
            {
            }
        };

        struct MeshModifierRegistryInternal
        {
            /** @brief 등록 목록입니다(플러그인의 모듈 서브시스템이 듭니다). 등록자는 넘겨받은 범위로 직접 찾는다 — 모듈을 올리는 때 게임 창구는 아직 묶이지 않았다. */
            static RegistrationList<MeshModifierRegistration>& getList() { return game::getSubsystem<MeshModifierRegistrySubsystem>()._listRegistration; }

            static bool isBefore( const MeshModifierRegistration* pLeft, const MeshModifierRegistration* pRight )
            {
                const int32 categoryOrder = string_view( pLeft->_pCategory ).compare( string_view( pRight->_pCategory ) );
                if ( categoryOrder != 0 )
                    return categoryOrder < 0;
                return string_view( pLeft->_pDisplayName ).compare( string_view( pRight->_pDisplayName ) ) < 0;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_MODULE_SUBSYSTEM( Engine, MeshModifierRegistrySubsystem, MeshModifierRegistrySubsystem );
} // namespace sw::editor

namespace sw::editor
{
    MeshModifierRegistration::MeshModifierRegistration( const utf8* pID, const utf8* pDisplayName, const utf8* pCategory, MeshModifierCreateFn pCreateFn, uint32 gpuKind )
        : _pID{ pID }
        , _pDisplayName{ pDisplayName }
        , _pCategory{ pCategory }
        , _pCreateFn{ pCreateFn }
        , _gpuKind{ gpuKind }
        , _subscription{}
    {
    }

    MeshModifierRegistration::MeshModifierRegistration( const utf8* pID, const utf8* pDisplayName, const utf8* pCategory, MeshModifierCreateFn pCreateFn, nullopt_t )
        : _pID{ pID }
        , _pDisplayName{ pDisplayName }
        , _pCategory{ pCategory }
        , _pCreateFn{ pCreateFn }
        , _gpuKind{ nullopt }
        , _subscription{}
    {
    }

    void MeshModifierRegistration::attach( const ISubsystemLocator& scope )
    {
        _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 항목이라 빈 구독을 받는다
        _subscription = getSubsystemFrom<MeshModifierRegistrySubsystem>( scope )._listRegistration.addSubscribed( this, "Mesh modifier id", _pID );
    }

    void MeshModifierRegistration::detach( const ISubsystemLocator& /*scope*/ )
    {
        _subscription.reset(); // 거절된 중복 등록은 빈 구독이고, 종료 때 표가 먼저 내려갔으면 구독이 이미 무효다
    }
} // namespace sw::editor

namespace sw::editor
{
    void MeshModifierRegistry::getRegistrations( vector<const MeshModifierRegistration*>& outListRegistration )
    {
        outListRegistration.clear();
        for ( const MeshModifierRegistration* pRegistration : MeshModifierRegistryInternal::getList().getItems() )
        {
            outListRegistration.push_back( pRegistration );
        }
        // 카테고리 · 표시 이름 순. 둘 다 같으면 목록 차례(id 순)를 지킨다
        VectorUtil::sort<SortStability::Stable>( outListRegistration, &MeshModifierRegistryInternal::isBefore );
    }

    const MeshModifierRegistration* MeshModifierRegistry::findRegistration( string_view id )
    {
        return MeshModifierRegistryInternal::getList().findByName( id );
    }

    unique_ptr<MeshModifier> MeshModifierRegistry::create( string_view id )
    {
        const MeshModifierRegistration* pRegistration = findRegistration( id );
        unique_ptr<MeshModifier>        modifier;
        if ( pRegistration != nullptr && pRegistration->_pCreateFn != nullptr )
            modifier = pRegistration->_pCreateFn();
        if ( modifier != nullptr )
        {
            modifier->setTypeID( pRegistration->_pID );
            modifier->setName( pRegistration->_pDisplayName );
            modifier->setGPUKind( pRegistration->_gpuKind );
        }
        return modifier;
    }
} // namespace sw::editor
