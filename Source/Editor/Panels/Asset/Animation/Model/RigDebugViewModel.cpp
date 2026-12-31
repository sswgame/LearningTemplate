#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/RigDebugViewModel.h"

#include "Core/Delegate/Delegate.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Commands/Asset/RigSaveParams.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"
#include "Editor/Viewport/Model/Gizmo/RigTargetGizmoViewModel.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRigDebugField{};
        template <>
        constexpr PrivateField<&RigInstance::_asset> kRigDebugField<struct InstanceAsset>{};

        struct RigDebugViewModelInternal
        {
            static constexpr float32 kMarkerRadius = 0.03f;
            /** @brief 디버그 드로우 카테고리입니다(`debugdraw.category RigDebug off` 로 끈다). */
            static constexpr const utf8* kDrawCategory = "RigDebug";

            /** @brief 고른 오브젝트 id 입니다(에디터 범위가 없으면 0). */
            static uint64 getSelectedObjectID()
            {
                const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
                return pSelection != nullptr ? pSelection->getPrimaryObjectID() : 0;
            }

            /** @brief 리그 컴포넌트와 같은 오브젝트의 스켈레탈 유닛입니다(없으면 nullptr). */
            static const SkeletalMeshComponent* findUnit( const PoseModifierComponent& modifier )
            {
                const GameObject& owner = modifier.getOwner();
                return owner.getComponent<SkeletalMeshComponent>();
            }

            /** @brief 오브젝트 id 와 노드 번호의 노드입니다(되돌리기 때 다시 찾는다, 없으면 nullptr). */
            static RigNode* findNode( uint64 objectID, uint32 nodeIndex )
            {
                PoseModifierComponent* pModifier = RigTargetGizmoViewModel::findModifier( objectID );
                if ( pModifier == nullptr || nodeIndex >= pModifier->getRigInstance().getNodeCount() )
                    return nullptr;
                return &pModifier->getRigInstance().getNode( nodeIndex );
            }

            static void applyWeight( uint64 objectID, uint32 nodeIndex, float32 weight )
            {
                if ( RigNode* pNode = findNode( objectID, nodeIndex ) )
                    pNode->setWeight( weight );
            }

            static void applyEnabled( uint64 objectID, uint32 nodeIndex, bool bEnabled )
            {
                if ( RigNode* pNode = findNode( objectID, nodeIndex ) )
                    pNode->setEnabled( bEnabled );
            }

            /** @brief 노드가 쓰는 본 이름을 "첫 본 (+n)" 꼴로 줄입니다. */
            static string describeBones( const Skeleton& skeleton, const vector<uint32>& listBone )
            {
                if ( listBone.empty() )
                    return string{ "-" };
                string text = listBone[0] < skeleton.getBoneCount() ? string{ skeleton.getBone( listBone[0] )._name.c_str() } : string{ "?" };
                if ( listBone.size() > 1 )
                    StringBuilder<>::appendFormatTo( text, " (+%#)", listBone.size() - 1 );
                return text;
            }

            /** @brief 본 @p boneName 과 그 조상의 이름을 고른 본부터 뿌리까지 차례로 모읍니다(노드 틀의 `{bone}` · `{bone1}` …). 없는 본이면 빈 목록입니다. */
            static vector<hashed_string> collectBoneChain( const Skeleton& skeleton, string_view boneName )
            {
                vector<hashed_string> listBone;
                optional<uint32>      bone = skeleton.findBoneIndex( hashed_string( boneName ) );
                while ( bone.has_value() )
                {
                    listBone.push_back( skeleton.getBone( *bone )._name );
                    const int32 parent = skeleton.getBone( *bone )._parentIndex;
                    bone               = parent >= 0 ? optional<uint32>{ static_cast<uint32>( parent ) } : nullopt;
                }
                return listBone;
            }

            /** @brief 고른 오브젝트의 묶인 리그 인스턴스입니다. 고른 것이 없거나 리그가 아직 묶이지 않았으면 nullptr 입니다(감시 값이 읽는다). */
            [[nodiscard]] static const RigInstance* findSelectedInstance()
            {
                const PoseModifierComponent* pModifier = RigTargetGizmoViewModel::findModifier( getSelectedObjectID() );
                return pModifier != nullptr && pModifier->getRigInstance().isInitialized() ? &pModifier->getRigInstance() : nullptr;
            }

            [[nodiscard]] static bool tryGetNodeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RigInstance* pInstance = findSelectedInstance();
                if ( pInstance == nullptr )
                    return false;
                outValue = static_cast<float64>( pInstance->getNodeCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetEnabledNodeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RigInstance* pInstance = findSelectedInstance();
                if ( pInstance == nullptr )
                    return false;
                uint32 enabledCount{ 0 };
                for ( uint32 nodeIndex = 0; nodeIndex < pInstance->getNodeCount(); ++nodeIndex )
                {
                    if ( pInstance->getNode( nodeIndex ).isEnabled() )
                        ++enabledCount;
                }
                outValue = static_cast<float64>( enabledCount );
                return true;
            }

            [[nodiscard]] static bool tryGetWeightSum( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RigInstance* pInstance = findSelectedInstance();
                if ( pInstance == nullptr )
                    return false;
                float64 weightSum{ 0.0 };
                for ( uint32 nodeIndex = 0; nodeIndex < pInstance->getNodeCount(); ++nodeIndex )
                {
                    weightSum += static_cast<float64>( pInstance->getNode( nodeIndex ).getWeight() );
                }
                outValue = weightSum;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorRigDebugNodeCount, "Editor.RigDebugNodeCount", "Rig nodes of the selected object's bound rig (fails while nothing with a bound rig is selected)",
                         &RigDebugViewModelInternal::tryGetNodeCount, Simulation );
    SW_AUTOMATION_WATCH( editorRigDebugEnabledNodeCount, "Editor.RigDebugEnabledNodeCount", "Enabled rig nodes of the selected object's bound rig",
                         &RigDebugViewModelInternal::tryGetEnabledNodeCount, Simulation );
    SW_AUTOMATION_WATCH( editorRigDebugWeightSum, "Editor.RigDebugWeightSum", "Sum of the node weights of the selected object's bound rig",
                         &RigDebugViewModelInternal::tryGetWeightSum, Simulation );

    /** @brief 플레이 밖에서 보이려고 창이 묶어 둔 리그입니다(`RigDebugViewModel::getOrCreateShownInstance`). */
    struct RigDebugEditRig
    {
        SharedAssetRef<RigAsset> _asset{};      ///< 리그 에셋(다시 읽힌 판을 따라간다)
        string                   _path{};       ///< `_asset` 을 받은 경로
        RigInstance              _instance{};   ///< 유닛 스켈레톤에 묶은 편집용 인스턴스
        IdentityToken            _contentID{};  ///< `_instance` 를 묶으려 한 리그 판
        IdentityToken            _skeletonID{}; ///< `_instance` 를 묶으려 한 스켈레톤 판
    };

    const vector<string>* RigDebugViewModel::State::findAttributeNames( const RigDebugAttributeRow& attribute ) const
    {
        if ( attribute._type == RigNodeAttributeType::Text )
            return nullptr;
        return attribute._type == RigNodeAttributeType::Bone ? &_listBoneName : &_listTargetName;
    }

    RigDebugViewModel::RigDebugViewModel()
        : _pEditRig{ make_unique<RigDebugEditRig>() }
        , _status{}
        , _listAttribute{}
        , _listBoneName{}
        , _listTargetName{}
        , _listNodeType{}
        , _listRigContentID{}
        , _listSkeletonID{}
        , _listAttributeNode{}
        , _selectedObjectID{ 0 }
        , _selectedNode{}
    {
    }

    RigDebugViewModel::~RigDebugViewModel() = default;

    const RigInstance* RigDebugViewModel::getOrCreateShownInstance( const PoseModifierComponent& modifier, bool& outbLive )
    {
        outbLive = modifier.getRigInstance().isInitialized();
        if ( outbLive )
            return &modifier.getRigInstance();
        // 플레이 밖 — 리그 파일을 유닛의 데이터 스켈레톤에 묶어 본다. 스켈레톤이 아직 없으면(읽는 중) 묶지 않는다(암묵 스켈레톤에는 본이 하나뿐이라 모든 노드가 오류를 낸다).
        const SkeletalMeshComponent* const pUnit   = RigDebugViewModelInternal::findUnit( modifier );
        const string&                      rigPath = modifier.getRigPath();
        const bool                         bNoUnit = pUnit == nullptr || pUnit->hasDataSkeleton() == false;
        if ( bNoUnit || rigPath.empty() )
            return nullptr;
        RigDebugEditRig& editRig = *_pEditRig;
        if ( editRig._path != rigPath )
        {
            editRig._asset = SharedAssetCache<RigAsset>::load( rigPath ); // 읽지 못하면 빈 참조다(읽기가 까닭을 남긴다) — 같은 경로를 프레임마다 다시 읽지 않는다
            editRig._path  = rigPath;
            editRig._contentID.reset();
        }
        const RigAsset* const pAsset = editRig._asset.get();
        if ( pAsset == nullptr )
            return nullptr;
        const IdentityToken& skeletonID = pUnit->getSkeleton().getContentID();
        const bool           bStale     = pAsset->getContentID() != editRig._contentID || skeletonID != editRig._skeletonID;
        if ( bStale )
        {
            // 못 묶어도 판을 적어 둔다 — 같은 판을 프레임마다 다시 묶어 같은 오류를 되풀이하지 않는다.
            editRig._contentID  = pAsset->getContentID();
            editRig._skeletonID = skeletonID;
            (void)RigSaveParams::bindEditInstance( editRig._instance, editRig._asset.snapshot(), pUnit->getSkeleton(), rigPath );
        }
        return editRig._instance.isInitialized() ? &editRig._instance : nullptr;
    }

    const RigInstance* RigDebugViewModel::findShownInstance( const PoseModifierComponent& modifier ) const
    {
        if ( modifier.getRigInstance().isInitialized() )
            return &modifier.getRigInstance();
        return _pEditRig->_instance.isInitialized() ? &_pEditRig->_instance : nullptr;
    }

    void RigDebugViewModel::refreshEditLists( const PoseModifierComponent& modifier, const RigInstance& instance )
    {
        using Internal                              = RigDebugViewModelInternal;
        const SkeletalMeshComponent* const pUnit    = Internal::findUnit( modifier );
        const IdentityToken                rigID    = kRigDebugField<InstanceAsset>.read( instance )->getContentID();
        const IdentityToken                boneID   = pUnit != nullptr ? pUnit->getSkeleton().getContentID() : IdentityToken{};
        const bool                         bRigSame = rigID == _listRigContentID && boneID == _listSkeletonID;
        if ( bRigSame && _listAttributeNode == _selectedNode )
            return;
        if ( bRigSame == false )
        {
            _listBoneName.clear();
            for ( uint32 boneIndex = 0; pUnit != nullptr && boneIndex < pUnit->getSkeleton().getBoneCount(); ++boneIndex )
            {
                _listBoneName.emplace_back( pUnit->getSkeleton().getBone( boneIndex )._name.c_str() );
            }
            _listTargetName.clear();
            for ( uint32 targetIndex = 0; targetIndex < instance.getTargetCount(); ++targetIndex )
            {
                _listTargetName.emplace_back( instance.getTargetDef( targetIndex )._name.c_str() );
            }
            // 틀 없이 등록한 종류(`Jiggle`)는 창에서 더하지 못한다 — 목록에 넣지 않는다.
            _listNodeType.clear();
            vector<string> listTypeName;
            RigNodeRegistry::collectNames( listTypeName );
            for ( string& typeName : listTypeName )
            {
                if ( RigSaveParams::hasNodeTemplate( typeName ) )
                    _listNodeType.push_back( std::move( typeName ) );
            }
        }
        // 고른 노드의 칸은 리그 파일에서 읽는다 — 인스턴스의 노드는 이름을 번호로 푼 뒤라 칸 글을 들지 않는다.
        _listAttribute.clear();
        vector<RigSaveParams::NodeAttribute> listAttribute;
        if ( _selectedNode.has_value() && *_selectedNode < instance.getNodeCount() )
            RigSaveParams::readNodeAttributes( modifier, instance.getNode( *_selectedNode ).getName(), listAttribute );
        for ( RigSaveParams::NodeAttribute& attribute : listAttribute )
        {
            _listAttribute.push_back( RigDebugAttributeRow{ std::move( attribute._key ), std::move( attribute._value ), attribute._type } );
        }
        _listRigContentID  = rigID;
        _listSkeletonID    = boneID;
        _listAttributeNode = _selectedNode;
    }

    void RigDebugViewModel::gather( State& outState )
    {
        using Internal = RigDebugViewModelInternal;
        outState._listNode.clear();
        outState._listTarget.clear();
        outState._content = RigDebugContent::NoRig;

        const uint64             objectID   = Internal::getSelectedObjectID();
        RigTargetGizmoViewModel& targetEdit = editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getRigTargetGizmo();
        if ( objectID != _selectedObjectID )
        {
            _selectedObjectID = objectID;
            _selectedNode     = nullopt;
            if ( targetEdit._targetIndex.has_value() )
                EditorToolModeRegistration::activate( EditorGizmoViewModel::kModeID ); // 옮기던 대상이 없어진다
            targetEdit = RigTargetGizmoViewModel{};
            _pEditRig  = make_unique<RigDebugEditRig>(); // 다른 오브젝트의 리그 · 스켈레톤이다(같은 경로라도 다시 받아 읽지 못했던 파일을 다시 읽는다)
        }
        outState._status       = _status;
        outState._targetStatus = targetEdit._status;
        outState._selectedNode = _selectedNode;
        outState._bLive        = SW_FALSE;

        const PoseModifierComponent* pModifier = RigTargetGizmoViewModel::findModifier( objectID );
        if ( pModifier == nullptr )
            return;
        bool                     bLive     = false;
        const RigInstance* const pInstance = getOrCreateShownInstance( *pModifier, bLive );
        if ( pInstance == nullptr )
        {
            outState._content = RigDebugContent::RigNotReady;
            return;
        }
        const RigInstance& instance = *pInstance;
        outState._content           = RigDebugContent::Rig;
        outState._bLive             = bLive ? SW_TRUE : SW_FALSE;
        outState._bCanSave          = pModifier->getRigPath().empty() ? SW_FALSE : SW_TRUE;
        refreshEditLists( *pModifier, instance );
        outState._listAttribute  = _listAttribute;
        outState._listBoneName   = _listBoneName;
        outState._listTargetName = _listTargetName;
        outState._listNodeType   = _listNodeType;

        const SkeletalMeshComponent* pUnit = Internal::findUnit( *pModifier );
        outState._listNode.resize( instance.getNodeCount() );
        for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
        {
            const RigNode&  node = instance.getNode( nodeIndex );
            State::NodeRow& row  = outState._listNode[nodeIndex];
            row._listBoneIndex.clear();
            node.collectWrittenBones( row._listBoneIndex );
            row._name       = node.getName().empty() ? "(unnamed)" : node.getName().c_str();
            row._typeName   = node.getTypeName().c_str();
            row._bonesText  = pUnit != nullptr ? Internal::describeBones( pUnit->getSkeleton(), row._listBoneIndex ) : string{ "?" };
            row._weightSlot = node.getWeightSlot().empty() ? "" : node.getWeightSlot().c_str();
            row._weight     = node.getWeight();
            // 커브 · 슬롯 · LOD 를 모두 곱한 이번 프레임 값 — 시퀀서 리그 슬롯 트랙이 움직이는 것이 여기 보인다. 플레이 밖의 편집용 인스턴스는 평가하지 않으니 파일 값 그대로다.
            const float32 restWeight = node.isEnabled() ? node.getWeight() : 0.0f;
            row._effective           = bLive ? instance.computeNodeWeight( nodeIndex ) : restWeight;
            row._bEnabled            = node.isEnabled() ? SW_TRUE : SW_FALSE;
        }

        // 대상 — 자기 유닛 대상(본 · 소켓)만 기즈모로 옮긴다. 바깥 대상(다른 유닛 · 오브젝트)은 부모 공간이 호스트 쪽에 있다.
        outState._listTarget.resize( instance.getTargetCount() );
        for ( uint32 targetIndex = 0; targetIndex < instance.getTargetCount(); ++targetIndex )
        {
            const RigTargetDef& def = instance.getTargetDef( targetIndex );
            optional<uint32>    bone;
            BoneTransform       combined{};
            const bool          bOwnUnit     = instance.tryGetOwnTargetBinding( targetIndex, bone, combined );
            const bool          bEditingThis = targetEdit._objectID == objectID && targetEdit._targetIndex == targetIndex;
            State::TargetRow&   row          = outState._listTarget[targetIndex];
            row._name                        = def._name.c_str();
            row._translation                 = bEditingThis && targetEdit._bPending == SW_TRUE ? targetEdit._pending._translation : def._offset._translation;
            row._bOwnUnit                    = bOwnUnit ? SW_TRUE : SW_FALSE;
            row._bGizmoOn                    = bEditingThis ? SW_TRUE : SW_FALSE;
        }
    }

    void RigDebugViewModel::toggleNodeSelection( uint32 nodeIndex )
    {
        _selectedNode = _selectedNode == nodeIndex ? nullopt : optional<uint32>{ nodeIndex };
    }

    void RigDebugViewModel::setNodeWeight( uint32 nodeIndex, float32 weight ) const
    {
        RigDebugViewModelInternal::applyWeight( _selectedObjectID, nodeIndex, weight );
    }

    void RigDebugViewModel::commitNodeWeight( uint32 nodeIndex, float32 weightBefore ) const
    {
        EditorTransaction transaction;
        using Internal       = RigDebugViewModelInternal;
        const RigNode* pNode = Internal::findNode( _selectedObjectID, nodeIndex );
        if ( pNode == nullptr )
            return;
        transaction.pushSceneStep( SW_UNDO_STEP( RigDebugViewModelInternal::applyWeight, _selectedObjectID, nodeIndex, weightBefore ),
                                   SW_UNDO_STEP( RigDebugViewModelInternal::applyWeight, _selectedObjectID, nodeIndex, pNode->getWeight() ), "Edit Rig Node Weight" );
    }

    void RigDebugViewModel::setNodeEnabled( uint32 nodeIndex, bool bEnabled ) const
    {
        EditorTransaction transaction;
        using Internal = RigDebugViewModelInternal;
        if ( Internal::findNode( _selectedObjectID, nodeIndex ) == nullptr )
            return;
        Internal::applyEnabled( _selectedObjectID, nodeIndex, bEnabled );
        transaction.pushSceneStep( SW_UNDO_STEP( RigDebugViewModelInternal::applyEnabled, _selectedObjectID, nodeIndex, bEnabled == false ),
                                   SW_UNDO_STEP( RigDebugViewModelInternal::applyEnabled, _selectedObjectID, nodeIndex, bEnabled ), "Toggle Rig Node" );
    }

    void RigDebugViewModel::saveToRig()
    {
        const PoseModifierComponent* pModifier = RigTargetGizmoViewModel::findModifier( _selectedObjectID );
        if ( pModifier == nullptr || pModifier->getRigPath().empty() )
            return;
        _status = RigSaveParams::writeToRigFile( *pModifier, RigSaveParams::makeFromNodes( pModifier->getRigInstance() ), "Save Rig Nodes" );
    }

    void RigDebugViewModel::addNode( string_view typeName, string_view boneName, string_view targetName )
    {
        using Internal                               = RigDebugViewModelInternal;
        const PoseModifierComponent* const pModifier = RigTargetGizmoViewModel::findModifier( _selectedObjectID );
        const SkeletalMeshComponent* const pUnit     = pModifier != nullptr ? Internal::findUnit( *pModifier ) : nullptr;
        const RigInstance* const           pInstance = pModifier != nullptr ? findShownInstance( *pModifier ) : nullptr;
        const bool                         bNoRig    = pUnit == nullptr || pInstance == nullptr || pModifier->getRigPath().empty();
        if ( bNoRig )
            return;
        const RigInstance&                instance = *pInstance;
        RigSaveParams::NodeTemplateParams templateParams;
        templateParams._type           = hashed_string( typeName );
        templateParams._target         = hashed_string( targetName );
        templateParams._listBone       = Internal::collectBoneChain( pUnit->getSkeleton(), boneName );
        templateParams._name           = EditorNaming::makeUniqueInterned( typeName, "", [&instance]( const hashed_string& name )
        { return instance.findNode( name ) != nullptr; } );
        const expected<string> itemXML = RigSaveParams::makeNodeXML( templateParams );
        if ( itemXML.has_value() == false )
        {
            _status = StringUtil::toString( itemXML.error() );
            return;
        }
        RigSaveParams params;
        params._listAddedNode.push_back( *itemXML );
        _status = RigSaveParams::writeToRigFile( *pModifier, params, "Add Rig Node" );
    }

    void RigDebugViewModel::removeNode( uint32 nodeIndex )
    {
        const PoseModifierComponent* const pModifier = RigTargetGizmoViewModel::findModifier( _selectedObjectID );
        const RigInstance* const           pInstance = pModifier != nullptr ? findShownInstance( *pModifier ) : nullptr;
        if ( pInstance == nullptr || pModifier->getRigPath().empty() )
            return;
        // 노드가 하나도 없는 리그는 읽히지 않는다(`RigAsset.RigNodesMustNot`) — 마지막 하나는 남긴다.
        if ( nodeIndex >= pInstance->getNodeCount() || pInstance->getNodeCount() < 2 )
            return;
        RigSaveParams params;
        params._listRemovedNode.push_back( pInstance->getNode( nodeIndex ).getName() );
        _status = RigSaveParams::writeToRigFile( *pModifier, params, "Remove Rig Node" );
        if ( _status == RigSaveParams::kSavedStatus )
            _selectedNode = nullopt; // 뒤 노드의 번호가 당겨진다
    }

    void RigDebugViewModel::setNodeAttribute( uint32 nodeIndex, string_view key, string_view value )
    {
        const PoseModifierComponent* const pModifier = RigTargetGizmoViewModel::findModifier( _selectedObjectID );
        const RigInstance* const           pInstance = pModifier != nullptr ? findShownInstance( *pModifier ) : nullptr;
        const bool                         bNoRig    = pInstance == nullptr || pModifier->getRigPath().empty() || nodeIndex >= pInstance->getNodeCount();
        const bool                         bNoEdit   = key.empty() || value.empty(); // 빈 값은 읽기가 받지 않는다 — 칸을 지우는 편집은 없다
        if ( bNoRig || bNoEdit )
            return;
        RigSaveParams params;
        params._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ pInstance->getNode( nodeIndex ).getName(), string{ key }, string{ value } } );
        _status = RigSaveParams::writeToRigFile( *pModifier, params, "Edit Rig Node" );
    }

    void RigDebugViewModel::setTargetGizmo( uint32 targetIndex, bool bOn ) const
    {
        RigTargetGizmoViewModel& targetEdit = editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getRigTargetGizmo();
        targetEdit                          = RigTargetGizmoViewModel{};
        targetEdit._objectID                = bOn ? _selectedObjectID : 0;
        targetEdit._targetIndex             = bOn ? optional<uint32>{ targetIndex } : nullopt;
        EditorToolModeRegistration::activate( bOn ? RigTargetGizmoViewModel::kModeID : EditorGizmoViewModel::kModeID );
    }

    void RigDebugViewModel::submitBoneMarkers( const float4& color )
    {
        using Internal                         = RigDebugViewModelInternal;
        const PoseModifierComponent* pModifier = RigTargetGizmoViewModel::findModifier( _selectedObjectID );
        const SkeletalMeshComponent* pUnit     = pModifier != nullptr ? Internal::findUnit( *pModifier ) : nullptr;
        const RigInstance*           pInstance = pModifier != nullptr ? findShownInstance( *pModifier ) : nullptr; // 플레이 밖에서도 고른 노드의 본을 보인다
        const bool                   bNoTarget = pUnit == nullptr || pInstance == nullptr || _selectedNode.has_value() == false || *_selectedNode >= pInstance->getNodeCount();
        if ( bNoTarget )
            return;
        vector<uint32> listBone;
        pInstance->getNode( *_selectedNode ).collectWrittenBones( listBone );
        const vector<float4x4>&  listModel = pUnit->getModelSpaceTransforms();
        const Skeleton&          skeleton  = pUnit->getSkeleton();
        const float4x4           world     = pUnit->getWorldMatrix();
        const hashed_string      category( Internal::kDrawCategory );
        DebugDrawQueueSubsystem& queue = editor::EditorSubsystem::getSubsystem<DebugDrawQueueSubsystem>();
        for ( const uint32 boneIndex : listBone )
        {
            if ( boneIndex >= listModel.size() || boneIndex >= skeleton.getBoneCount() )
                continue;
            const float3 position = float3::transform( listModel[boneIndex].getTranslation(), world );
            queue.drawSphere( position, Internal::kMarkerRadius, color, Duration::zero(), category );
            queue.drawText( position, skeleton.getBone( boneIndex )._name.c_str(), color, Duration::zero(), category );
        }
    }
} // namespace sw::editor
