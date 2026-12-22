#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorSiblingOrder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include <limits>

namespace sw::editor
{
    optional<uint32> SiblingOrderKey::between( optional<uint32> previous, optional<uint32> next )
    {
        constexpr uint32 kMaxKey = std::numeric_limits<uint32>::max();
        if ( previous.has_value() == false && next.has_value() == false )
            return kAppendStep;
        if ( next.has_value() == false ) // 끝에 더한다 — 간격을 두고, `uint32` 끝이 가까우면 남은 틈의 가운데
        {
            const uint32 room = kMaxKey - *previous;
            if ( room == 0 )
                return nullopt;
            return *previous + ( room > kAppendStep ? kAppendStep : ( room + 1 ) / 2 );
        }
        if ( previous.has_value() == false ) // 앞에 더한다 — 0 아래 키는 없으므로 [0, next) 의 가운데
        {
            if ( *next == 0 )
                return nullopt;
            return *next > kAppendStep ? *next - kAppendStep : *next / 2;
        }
        if ( *next <= *previous || *next - *previous < 2 )
            return nullopt;
        return *previous + ( *next - *previous ) / 2;
    }

    void SiblingOrderKey::spread( uint32 count, vector<uint32>& outListKey )
    {
        outListKey.clear();
        outListKey.reserve( count );
        // 간격은 `kAppendStep` 이되, 형제가 아주 많으면 `uint32` 안에 다 들게 줄인다(마지막 키 뒤에도 틈을 남긴다).
        const uint64 widest = static_cast<uint64>( std::numeric_limits<uint32>::max() ) / ( static_cast<uint64>( count ) + 1 );
        const uint64 step   = widest < kAppendStep ? ( widest == 0 ? 1 : widest ) : kAppendStep;
        for ( uint32 index = 0; index < count; ++index )
        {
            outListKey.push_back( static_cast<uint32>( step * ( static_cast<uint64>( index ) + 1 ) ) );
        }
    }
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        struct EditorSiblingOrderInternal
        {
            static const utf8* getUndoLabel()
            {
                return "Reorder GameObject";
            }

            /** @brief @p pParent 아래 형제를 표시 순서로 모읍니다. 부모가 없으면 씬의 루트입니다. */
            static void collectSiblings( GameObjectManager& manager, const GameObject* pParent, vector<GameObject*>& outListSibling )
            {
                if ( pParent != nullptr )
                    EditorSiblingOrder::collectChildrenInOrder( *pParent, outListSibling );
                else
                    EditorSceneCommands::collectRootsInOrder( manager, outListSibling );
            }

            /** @brief 정한 키를 쓰고 오브젝트마다 (id, 키) 데이터 단계를 남깁니다(호출하는 쪽의 트랜잭션 안 — 한 단계로 묶인다). */
            static void applyKeys( EditorTransaction& transaction, const vector<EditorSiblingOrder::SiblingOrderEdit>& listEdit )
            {
                for ( const EditorSiblingOrder::SiblingOrderEdit& edit : listEdit )
                {
                    const uint32 beforeKey = edit._pObject->getSiblingOrder();
                    edit._pObject->setSiblingOrder( edit._key );
                    transaction.recordSiblingOrder( edit._pObject, beforeKey, edit._key, getUndoLabel() );
                }
            }
        };
    } // namespace

    bool EditorSiblingOrder::isBefore( const GameObject* pLeft, const GameObject* pRight )
    {
        if ( pLeft->getSiblingOrder() != pRight->getSiblingOrder() )
            return pLeft->getSiblingOrder() < pRight->getSiblingOrder();
        return pLeft->getObjectID() < pRight->getObjectID();
    }

    void EditorSiblingOrder::sortSiblings( vector<GameObject*>& inoutListSibling )
    {
        VectorUtil::sort<SortStability::Stable>( inoutListSibling, &EditorSiblingOrder::isBefore );
    }

    void EditorSiblingOrder::collectChildrenInOrder( const GameObject& parent, vector<GameObject*>& outListChild )
    {
        parent.getChildren( outListChild );
        sortSiblings( outListChild );
    }

    void EditorSiblingOrder::planKeys( const vector<GameObject*>& listSibling, size_t movedPosition, vector<SiblingOrderEdit>& outListEdit )
    {
        outListEdit.clear();
        if ( movedPosition >= listSibling.size() )
            return;
        GameObject*            pMoved   = listSibling[movedPosition];
        const optional<uint32> previous = movedPosition > 0 ? optional<uint32>{ listSibling[movedPosition - 1]->getSiblingOrder() } : optional<uint32>{ nullopt };
        const optional<uint32> next     = movedPosition + 1 < listSibling.size() ? optional<uint32>{ listSibling[movedPosition + 1]->getSiblingOrder() } : optional<uint32>{ nullopt };
        const uint32           current  = pMoved->getSiblingOrder();
        const bool             bFits    = ( previous.has_value() == false || *previous < current ) && ( next.has_value() == false || current < *next );
        if ( bFits )
            return;
        const optional<uint32> key = SiblingOrderKey::between( previous, next );
        if ( key.has_value() )
        {
            outListEdit.push_back( SiblingOrderEdit{ pMoved, *key } );
            return;
        }
        // 틈이 없다(옛 씬의 같은 키 · 다 찬 틈) — 이 부모의 형제만 고르게 다시 편다.
        vector<uint32> listKey;
        SiblingOrderKey::spread( static_cast<uint32>( listSibling.size() ), listKey );
        for ( size_t position = 0; position < listSibling.size(); ++position )
        {
            if ( listSibling[position]->getSiblingOrder() != listKey[position] )
                outListEdit.push_back( SiblingOrderEdit{ listSibling[position], listKey[position] } );
        }
    }

    bool EditorSiblingOrder::moveBeside( GameObjectManager& manager, GameObject* pDragged, GameObject* pTarget, StepDirection side, const GameObject* pSkip )
    {
        using Internal = EditorSiblingOrderInternal;
        EditorTransaction transaction{ Internal::getUndoLabel() }; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Move beside" ) == false )
            return false;
        const bool bInvalidDragTarget = pDragged == nullptr || pTarget == nullptr || pDragged == pTarget;
        if ( bInvalidDragTarget )
            return false;
        GameObject* pNewParent = pTarget->getParent();
        if ( pNewParent != nullptr && EditorSceneCommands::wouldCreateParentCycle( pDragged, pNewParent ) )
            return false;

        if ( pDragged->getParent() != pNewParent )
        {
            const bool bMoved = pNewParent != nullptr ? EditorSceneCommands::reparent( transaction, pDragged, pNewParent, Internal::getUndoLabel() )
                                                      : EditorSceneCommands::unparent( transaction, pDragged, Internal::getUndoLabel() );
            if ( bMoved == false )
            {
                transaction.cancel();
                return false;
            }
        }

        vector<GameObject*> listSibling;
        Internal::collectSiblings( manager, pNewParent, listSibling );
        VectorUtil::removeSingle( listSibling, pDragged );
        if ( pSkip != nullptr )
            VectorUtil::removeSingle( listSibling, pSkip );
        const optional<size_t> targetPosition = VectorUtil::findIndex( listSibling, pTarget );
        size_t                 insertPosition = listSibling.size();
        if ( targetPosition.has_value() )
            insertPosition = side == StepDirection::Next ? *targetPosition + 1 : *targetPosition;
        listSibling.insert( listSibling.begin() + static_cast<ptrdiff_t>( insertPosition ), pDragged );
        vector<SiblingOrderEdit> listEdit;
        planKeys( listSibling, insertPosition, listEdit );
        Internal::applyKeys( transaction, listEdit );
        return true;
    }

    bool EditorSiblingOrder::moveStep( GameObjectManager& manager, GameObject* pObject, StepDirection direction, const GameObject* pSkip )
    {
        if ( pObject == nullptr )
            return false;
        const bool          bNext = direction == StepDirection::Next;
        vector<GameObject*> listSibling;
        EditorSiblingOrderInternal::collectSiblings( manager, pObject->getParent(), listSibling );
        if ( pSkip != nullptr )
            VectorUtil::removeSingle( listSibling, pSkip );
        const optional<size_t> position = VectorUtil::findIndex( listSibling, pObject );
        if ( position.has_value() == false )
            return false;
        if ( bNext ? *position + 1 >= listSibling.size() : *position == 0 )
            return false;
        GameObject* pNeighbor = listSibling[bNext ? *position + 1 : *position - 1];
        return moveBeside( manager, pObject, pNeighbor, direction, pSkip );
    }

    bool EditorSiblingOrder::isFolder( const GameObject& object )
    {
        return object.getTags().hasTag( TagRegistry::requireNative( kFolderTagName ), TagMatch::Exact );
    }

    GameObject* EditorSiblingOrder::createFolder( GameObjectManager& manager, GameObject* pParent )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Create folder" ) == false )
            return nullptr;
        EditorTransaction transaction{ "Create Folder" };
        GameObject*       pFolder = EditorSceneCommands::create( transaction, &manager, pParent );
        if ( pFolder == nullptr )
        {
            transaction.cancel(); // 구간 전체를 버린다 — 닫기(소멸자)는 하지 않는다
            return nullptr;
        }
        (void)EditorSceneCommands::rename( transaction, pFolder, "Folder" ); // 이름이 겹치면 매니저가 번호를 붙인다
        transaction.modify( pFolder, "Create Folder", [pFolder]()
        {
            pFolder->addTag( TagRegistry::requireNative( kFolderTagName ) );
            return true;
        } );
        return pFolder;
    }
} // namespace sw::editor
