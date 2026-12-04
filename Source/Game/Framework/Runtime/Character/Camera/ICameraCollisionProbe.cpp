#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/ICameraCollisionProbe.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Collision/SweepHit.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 구를 상자 하나에 쓸어 닿는 거리(@p from 기준)를 @p inoutNearest 보다 가까우면 줄입니다. */
        void sweepAgainst( const float3& from, const float3& displacement, float32 length, float32 radius, const AABB& box,
                           float32& inoutNearest, bool& inoutHit )
        {
            SweepHit hit{};
            if ( SweepHit::sweepSphere( from, radius, displacement, box, hit ) == false )
                return;
            const float32 distance = hit._hitFraction * length;
            if ( inoutHit == false || distance < inoutNearest )
            {
                inoutNearest = distance;
                inoutHit     = true;
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    CameraBoxCollisionProbe::CameraBoxCollisionProbe()
        : _listBox{}
    {
    }

    bool CameraBoxCollisionProbe::sweepSphere( const float3& from, const float3& to, float32 radius, const vector<hashed_string>& /*listLayer*/, float32& outDistance ) const
    {
        const float3  displacement = to - from;
        const float32 length       = displacement.getLength();
        float32       nearest      = length;
        bool          bHit         = false;
        if ( length <= MathUtil::kEpsilon )
            return false;
        for ( const AABB& box : _listBox )
        {
            sweepAgainst( from, displacement, length, radius, box, nearest, bHit );
        }
        outDistance = nearest;
        return bHit;
    }

    SceneCameraProbe::SceneCameraProbe( const GameObjectManager& manager, uint64 ignoredObjectID )
        : _pManager{ &manager }
        , _ignoredObjectID{ ignoredObjectID }
        , _listHit3D{}
        , _listHit2D{}
    {
    }

    void SceneCameraProbe::rebind( const GameObjectManager& manager, uint64 ignoredObjectID )
    {
        _pManager        = &manager;
        _ignoredObjectID = ignoredObjectID;
    }

    uint32 SceneCameraProbe::computeLayerMask( const vector<hashed_string>& listLayer ) const
    {
        // 프리셋이 적은 레이어(보통 세상의 막는 것)만 — 래그돌 뼈 · 파편 · 캐릭터 캡슐에 암이 걸리지 않게 한다. 물리 설정이 없는 씬은 레이어가 없어 모두 본다.
        const PhysicsSettings* pSettings = _pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findSettings();
        if ( pSettings == nullptr )
            return MathUtil::kMaxUInt32;
        uint32 layerMask = 0;
        for ( const hashed_string& layerID : listLayer )
        {
            if ( const optional<uint8> layer = pSettings->findLayerIndex( layerID ) )
            {
                layerMask |= 1u << *layer;
                continue;
            }
            const string_view layerName( layerID.c_str() );
            SW_LOG_ERROR_ONCE_FOR_ID( "CameraProbe.UnknownLayer", layerName, "camera collision layer '%#' is not a physics layer - the arm ignores it", layerID.c_str() );
        }
        return layerMask;
    }

    bool SceneCameraProbe::sweepSphere( const float3& from, const float3& to, float32 radius, const vector<hashed_string>& listLayer, float32& outDistance ) const
    {
        const float3  displacement = to - from;
        const float32 length       = displacement.getLength();
        if ( length <= MathUtil::kEpsilon )
            return false;
        const uint32 layerMask = computeLayerMask( listLayer );
        if ( layerMask == 0 )
            return false;
        float32         nearest = length;
        bool            bHit    = false;
        CharacterRayHit hit;
        if ( CharacterRayHit::sphereCast3D( *_pManager, from, displacement, length, radius, layerMask, _ignoredObjectID, hit ) )
        {
            nearest = hit._distance;
            bHit    = true;
        }
        // 2D 씬(2D 콜라이더 포함)은 XY 평면 — 암의 평면 성분으로 원을 쓸고, 닿은 비율을 3D 길이로 되돌린다. 암이 Z 로만 뻗으면 평면에서 걸리는 것이 없다.
        const float32 planarLength = float2{ displacement._x, displacement._y }.getLength();
        if ( planarLength > MathUtil::kEpsilon &&
             CharacterRayHit::circleCast2D( *_pManager, from, displacement, planarLength, radius, layerMask, _ignoredObjectID, hit ) )
        {
            const float32 distance = hit._distance / planarLength * length;
            if ( bHit == false || distance < nearest )
            {
                nearest = distance;
                bHit    = true;
            }
        }
        outDistance = nearest;
        return bHit;
    }

    void SceneCameraProbe::collectOccluders( const float3& from, const float3& to, float32 radius, const vector<hashed_string>& listLayer, vector<uint64>& inoutListObjectID ) const
    {
        const float3  displacement = to - from;
        const float32 length       = displacement.getLength();
        const uint32  layerMask    = length > MathUtil::kEpsilon ? computeLayerMask( listLayer ) : 0u;
        if ( layerMask == 0 )
            return;
        PhysicsQueryFilter filter;
        filter._layerMask      = layerMask;
        filter._ignoreUserData = _ignoredObjectID;
        const size_t first     = inoutListObjectID.size();
        // 물리 질의가 바디마다 가장 가까운 닿음 하나를 가까운 순으로 남긴다. 오브젝트 하나가 바디 여럿이어도 한 번만 넣는다.
        const auto addObject = [&inoutListObjectID, first]( uint64 objectID )
        {
            if ( objectID == 0 )
                return;
            for ( size_t index = first; index < inoutListObjectID.size(); ++index )
            {
                if ( inoutListObjectID[index] == objectID )
                    return;
            }
            inoutListObjectID.push_back( objectID );
        };
        if ( const IPhysicsScene3D* pScene = _pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D() )
        {
            PhysicsShapeDesc3D sphere;
            sphere._type   = PhysicsShapeType3D::Sphere;
            sphere._radius = MathUtil::max( radius, MathUtil::kEpsilon );
            _listHit3D.clear();
            (void)pScene->shapeCastAll( sphere, from, quaternion::Identity, displacement * ( 1.0f / length ), length, filter, _listHit3D );
            for ( const PhysicsCastHit3D& hit : _listHit3D )
            {
                addObject( hit._userData );
            }
        }
        // 2D 씬은 XY 평면의 원 쓸기다(`sweepSphere` 와 같다).
        const float2           planar{ displacement._x, displacement._y };
        const float32          planarLength = planar.getLength();
        const IPhysicsScene2D* pScene2D     = _pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D();
        if ( pScene2D != nullptr && planarLength > MathUtil::kEpsilon )
        {
            PhysicsShapeDesc2D circle;
            circle._type   = PhysicsShapeType2D::Circle;
            circle._radius = MathUtil::max( radius, MathUtil::kEpsilon );
            _listHit2D.clear();
            (void)pScene2D->shapeCastAll( circle, float2{ from._x, from._y }, 0.0f, planar * ( 1.0f / planarLength ), planarLength, filter, _listHit2D );
            for ( const PhysicsCastHit2D& hit : _listHit2D )
            {
                addObject( hit._userData );
            }
        }
    }
} // namespace sw
