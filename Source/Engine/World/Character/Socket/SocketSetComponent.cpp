#include "pch.h"

#include "Engine/World/Character/Socket/SocketSetComponent.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/CharacterDataCache.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    SocketSetComponent::SocketSetComponent( GameObject& owner )
        : Component{ owner }
        , _socketSet{}
        , _boneRequirement{}
    {
        setCanEverTick( false );
    }

    void SocketSetComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadSocketSet();
    }

    void SocketSetComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( SocketSetComponent, _socketSetPath ) )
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
            SW_LOG_ERROR_ID( "SocketSet.SocketSetCouldNot", "'%#': socket set '%#' could not be loaded", getOwnerName().c_str(), _socketSetPath.c_str() );
        validateAgainstUnit();
        // 소켓이 따르는 본은 본 LOD 가 빼지 않는다 — 빠지면 총구 · 칼 끝 · 상호작용 마커가 레퍼런스 포즈로 굳는다.
        _boneRequirement.reset();
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit == nullptr || _socketSet == nullptr )
            return;
        vector<hashed_string> boneList;
        for ( const SocketDef& socket : _socketSet->getSockets() )
        {
            if ( socket._parent.empty() == false )
                boneList.push_back( socket._parent );
        }
        for ( const VirtualBoneDef& virtualBone : _socketSet->getVirtualBones() )
        {
            boneList.push_back( virtualBone._from );
            boneList.push_back( virtualBone._to );
        }
        _boneRequirement = pUnit->requireBones( std::move( boneList ) );
    }

    void SocketSetComponent::validateAgainstUnit() const
    {
        const SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( _socketSet == nullptr || pUnit == nullptr )
            return;
        if ( pUnit->hasDataSkeleton() == false )
            return; // 데이터 스켈레톤을 받지 않은 유닛(전용 서버)은 견줄 뼈가 없다 — 암묵 스켈레톤의 뼈 하나와 견주면 모든 소켓이 틀렸다고 나온다
        CharacterBoneArray bones;
        CharacterPoseUtil::makeBindBones( pUnit->getSkeleton(), bones );
        ValidationContext issues;
        if ( _socketSet->validateBones( bones._nameList, &issues ) == false )
        {
            for ( const ValidationIssue& issue : issues.getIssues() )
            {
                SW_LOG_WRITE( sw::LogLevel::Error, issue._pLogID, "'%#': socket set '%#' names bones the skeleton does not have: %#", getOwnerName().c_str(), _socketSetPath.c_str(),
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
        const optional<float4x4> unitTransform = computeUnitTransform( *_socketSet, *pSocket, pUnit );
        if ( unitTransform.has_value() == false )
            return false;
        outUnitTransform = *unitTransform;
        return true;
    }

    optional<float4x4> SocketSetComponent::computeUnitTransform( const SocketSet& sockets, const SocketDef& socket, const SkeletalMeshComponent* pUnit )
    {
        // 부모 해석은 바인드 본으로 푸는 SocketSet 과 같고, 본은 유닛의 지금 포즈에서 읽는다.
        const auto findBoneModel = [pUnit]( const hashed_string& name ) -> optional<float4x4>
        {
            float4x4 model;
            if ( pUnit == nullptr || pUnit->findBoneModelTransform( name, model ) == false )
                return nullopt; // 유닛이 없거나 본이 없다
            return model;
        };
        const optional<float4x4> parent = sockets.findParentTransform( socket, findBoneModel );
        if ( parent.has_value() == false )
            return nullopt;
        return socket.makeLocalTransform() * *parent;
    }

    bool SocketSetComponent::tryGetSocketWorldTransform( const GameObject& object, const hashed_string& name, float4x4& outWorldTransform )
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
        if ( tryGetSocketWorldTransform( object, name, world ) )
        {
            outPosition = world.getTranslation();
            return true;
        }
        const SceneComponent* pRoot = object.getPrimarySceneComponent();
        outPosition                 = pRoot != nullptr ? pRoot->getWorldPosition() : float3{};
        return false;
    }
} // namespace sw
