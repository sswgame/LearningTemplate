#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

namespace sw
{
    PhysicsShapeDesc3D::PhysicsShapeDesc3D() = default;

    optional<float3> PhysicsShapeDesc3D::findPrimitiveHalfExtents() const
    {
        switch ( _type )
        {
            case PhysicsShapeType3D::Box:
                return _halfExtents;
            case PhysicsShapeType3D::Sphere:
                return float3{ _radius, _radius, _radius };
            case PhysicsShapeType3D::Capsule:
                return float3{ _radius, _halfHeight + _radius, _radius };
            case PhysicsShapeType3D::ConvexHull:
            case PhysicsShapeType3D::TriangleMesh:
                return nullopt;
        }
        return nullopt;
    }
} // namespace sw
