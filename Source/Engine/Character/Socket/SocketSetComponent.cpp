#include "pch.h"

#include "Engine/Character/Socket/SocketSetComponent.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Character/CharacterDataCache.h"
#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/Character/Socket/SocketSet.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        struct SocketSetComponentInternal
        {
            /** @brief 본 하나의 유닛 공간 행렬입니다(유닛이 없거나 본이 없으면 false). */
            [[nodiscard]] static bool findBone( const SkeletalMeshComponent* pUnit, const hashed_string& boneName, float4x4& outTransform )
            {
                return pUnit != nullptr && pUnit->findBoneModelTransform( boneName, outTransform );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SocketSetComponent::SocketSetComponent()
        : _socketSet{}
        , _boneRequirement{}
    {
        setCanEverTick( false );
    }

    void SocketSetComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadSocketSet();
    }

    void SocketSetComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        static const hashed_string s_pathName( "_socketSetPath" );
        if ( propertyName == s_pathName )
            loadSocketSet();
    }

    void SocketSetComponent::setSocketSetPath( string_view path )
    {
        _socketSetPath = path;
        loadSocketSet();
    }

    void SocketSetComponent::loadSocketSet()
    {
        _socketSet = _socketSetPath.acquire();
        if ( _socketSetPath.empty() == false && _socketSet == nullptr )
            SW_LOG_ERROR_ID( "SocketSet.SocketSetCouldNot", "'%#': socket set '%#' could not be loaded", getOwner() != nullptr ? getOwner()->getName().c_str() : "(no owner)", _socketSetPath.c_str() );
        validateAgainstUnit();
        // 소켓이 따르는 본은 본 LOD 가 빼지 않는다 — 빠지면 총구 · 칼 끝 · 상호작용 마커가 레퍼런스 포즈로 굳는다.
        _boneRequirement.reset();
        SkeletalMeshComponent* pUnit = getOwner() != nullptr ? getOwner()->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( pUnit == nullptr || _socketSet == nullptr )
            return;
        vector<hashed_string> listBone;
        for ( const SocketDef& socket : _socketSet->getSockets() )
        {
            if ( socket._parent.empty() == false )
                listBone.push_back( socket._parent );
        }
        for ( const VirtualBoneDef& virtualBone : _socketSet->getVirtualBones() )
        {
            listBone.push_back( virtualBone._from );
            listBone.push_back( virtualBone._to );
        }
        _boneRequirement = pUnit->requireBones( std::move( listBone ) );
    }

    void SocketSetComponent::validateAgainstUnit() const
    {
        const GameObject*            pOwner = getOwner();
        const SkeletalMeshComponent* pUnit  = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( _socketSet == nullptr || pUnit == nullptr )
            return;
        CharacterBoneArray bones;
        CharacterPoseUtil::makeBindBones( pUnit->getSkeleton(), bones );
        ValidationContext issues;
        if ( _socketSet->validateBones( bones, &issues ) == false )
        {
            for ( const ValidationIssue& issue : issues.getIssues() )
            {
                SW_LOG_WRITE( sw::LogLevel::Error, issue._pLogID, "'%#': socket set '%#' names bones the skeleton does not have: %#", pOwner->getName().c_str(), _socketSetPath.c_str(),
                              issue._message.c_str() );
            }
        }
    }

    bool SocketSetComponent::computeSocketUnitTransform( const hashed_string& socketName, const SkeletalMeshComponent* pUnit, float4x4& outUnitTransform ) const
    {
        if ( _socketSet == nullptr )
            return false;
        const SocketDef* pSocket = _socketSet->findSocket( socketName );
        if ( pSocket == nullptr )
            return false;
        // 부모 해석은 바인드 본으로 푸는 SocketSet 과 같고, 본은 유닛의 지금 포즈에서 읽는다.
        const auto findBoneModel = [pUnit]( const hashed_string& name ) -> optional<float4x4>
        {
            float4x4 model;
            if ( SocketSetComponentInternal::findBone( pUnit, name, model ) == false )
                return nullopt;
            return model;
        };
        const optional<float4x4> parent = _socketSet->findParentTransform( *pSocket, findBoneModel );
        if ( parent.has_value() == false )
            return false;
        outUnitTransform = pSocket->makeLocalTransform() * *parent;
        return true;
    }

    bool SocketSetComponent::findSocketWorldTransform( const GameObject& object, const hashed_string& name, float4x4& outWorldTransform )
    {
        const SkeletalMeshComponent* pUnit  = object.getComponent<SkeletalMeshComponent>();
        const SceneComponent*        pFrame = pUnit != nullptr ? pUnit : object.getPrimarySceneComponent();
        if ( pFrame == nullptr || name.empty() )
            return false;
        const SocketSetComponent* pSockets = object.getComponent<SocketSetComponent>();
        float4x4                  unitTransform;
        const bool                bFound = ( pSockets != nullptr && pSockets->computeSocketUnitTransform( name, pUnit, unitTransform ) ) ||
                            ( pUnit != nullptr && ( pUnit->findSkeletonSocketTransform( name, unitTransform ) || pUnit->findBoneModelTransform( name, unitTransform ) ) );
        if ( bFound == false )
            return false;
        outWorldTransform = unitTransform * pFrame->getWorldMatrix();
        return true;
    }

    bool SocketSetComponent::findSocketWorldPosition( const GameObject& object, const hashed_string& name, float3& outPosition )
    {
        float4x4 world;
        if ( findSocketWorldTransform( object, name, world ) )
        {
            outPosition = world.getTranslation();
            return true;
        }
        const SceneComponent* pRoot = object.getPrimarySceneComponent();
        outPosition                 = pRoot != nullptr ? pRoot->getWorldPosition() : float3{};
        return false;
    }
} // namespace sw
