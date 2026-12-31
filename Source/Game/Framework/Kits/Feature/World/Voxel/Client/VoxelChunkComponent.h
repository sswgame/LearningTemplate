/**
 * @file VoxelChunkComponent.h
 * @brief 청크 하나를 화면에 그리는 컴포넌트입니다. 월드 뷰(`VoxelWorldViewComponent`)가 요청하면 월드에서 이 청크를 메싱해, 자기 오브젝트의 불투명 메시와 물 메시를 다시 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;
    class Mesh;
    class MeshComponent;

    /**
     * @class VoxelChunkComponent
     * @brief 청크 프리팹의 컴포넌트입니다. 같은 오브젝트에 불투명 메시(첫 메시 컴포넌트)와 물 메시(이름 `_waterMeshName`)가 있습니다.
     * @details 메시는 프리팹에 들어 있지 않고, 이 컴포넌트가 절차적으로 만들어 보관합니다.
     *          월드 뷰가 틱 뒤에 `requestRebuild` 로 요청하면, 다음 틱의 기본 그룹(`DuringPhysics`)에서 디렉터의 월드를 읽어 메싱합니다.
     *          이때 청크들은 엔진 메시(탄젠트 · 경계)까지 서로 나란히 짓습니다. 지은 메시로 갈아 끼우는 일만 틱이 끝난 뒤 게임 스레드에서 합니다.
     *          새 메시를 만들어 교체하므로 렌더러가 그리는 중인 정점 버퍼를 덮어쓰지 않습니다. 이전 메시는 컴포넌트가 해제할 때 사라집니다.
     */
    REFLECT( Category = "Voxel", DisplayName = "Voxel Chunk", Tooltip = "Procedural opaque and water meshes of one voxel chunk" )
    class SW_KIT_CLIENT_API VoxelChunkComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        explicit VoxelChunkComponent( GameObject& owner );
        ~VoxelChunkComponent() override;

        void onTick( TickContext& context ) override;

        /** @brief 디렉터와 청크 번호를 정합니다. 월드 뷰가 청크를 스폰한 뒤에 부릅니다. */
        void assignChunk( GameObjectHandle gameMode, int32 chunkX, int32 chunkZ );
        /** @brief 불투명 메시(첫 메시 컴포넌트, 물 메시와 같으면 nullptr)와 물 메시(이름 `_waterMeshName`)입니다. 월드 뷰가 머티리얼 아틀라스 칸을 견줄 때 씁니다. */
        void findMeshes( MeshComponent*& pOutOpaque, MeshComponent*& pOutWater ) const;
        /** @brief 청크 판 @p revision 으로 다음 틱에 메시를 다시 만들도록 요청합니다. 월드 뷰가 틱 뒤 게임 스레드에서 부릅니다 — 블록 머티리얼의 아틀라스 칸을 견주기 전에는 부르지 않는다. */
        void requestRebuild( uint32 revision )
        {
            _requestedRevision = revision;
            _bRebuildRequested = SW_TRUE;
        }
        /** @brief 마지막으로 메싱을 요청한 청크 판입니다. 아직 요청하지 않았으면 비어 있다. 월드 뷰가 월드의 판과 견준다(월드는 누가 그렸는지 모른다). */
        optional<uint32> findRequestedRevision() const { return _requestedRevision; }
        /** @brief 요청한 메싱이 아직 화면의 메시에 닿지 않았으면 true 입니다. */
        bool hasPendingMesh() const { return _bRebuildRequested == SW_TRUE || _bApplyScheduled == SW_TRUE; }

    private:
        /** @brief 틱에서 지은 메시로 갈아 끼웁니다. 틱이 끝난 뒤 게임 스레드에서 부르고, 면이 없으면 메시를 숨깁니다. */
        void           applyMeshes();
        MeshComponent* findWaterMesh() const;

    private:
        PROPERTY( Category = "Chunk", DisplayName = "Chunk X", Min = 0 )
        int32 _chunkX{ 0 };
        PROPERTY( Category = "Chunk", DisplayName = "Chunk Z", Min = 0 )
        int32 _chunkZ{ 0 };
        PROPERTY( Required, Category = "Chunk", DisplayName = "Water Mesh", Tooltip = "Component name of the translucent water mesh" )
        hashed_string _waterMeshName{};

        PROPERTY( NoSave )
        shared_ptr<Mesh> _builtOpaqueMesh; ///< 틱에서 지어 `applyMeshes` 가 달 때까지만 쥔다. 면이 없으면 nullptr
        PROPERTY( NoSave )
        shared_ptr<Mesh> _builtWaterMesh;
        PROPERTY( NoSave )
        optional<uint32> _requestedRevision;
        PROPERTY( NoSave )
        uint8 _bRebuildRequested : 1;
        PROPERTY( NoSave )
        uint8                  _bApplyScheduled : 1;
        [[maybe_unused]] uint8 _reserved        : 6;
    };
} // namespace sw
