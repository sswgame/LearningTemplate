/**
 * @file BodyCaptureSource.h
 * @brief 동적 강체를 붙잡는 `ICaptureSource` 구현입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ICaptureSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class BodyCaptureSource
     * @brief 태그를 가진 동적 강체를 키네마틱으로 넘겨받고, 놓을 때 종류를 되돌리고 속도를 줍니다(`GrabberComponent` 와 같은 길). 키는 오브젝트 id 입니다.
     * @details 방금 놓은 강체는 범위를 벗어날 때까지 다시 잡지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API BodyCaptureSource final : public ICaptureSource
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 쥔 강체 하나의 원래 종류입니다. */
        REFLECT( DevReflect )
        struct Record
        {
            REFLECT_BODY( DevReflect );
            uint64          _objectID{ 0 };
            PhysicsBodyType _bodyType{ PhysicsBodyType::Dynamic };
        };

        BodyCaptureSource() = default;

        void setBodyTags( const TagContainer& bodyTags ) { _bodyTags = bodyTags; }

        void               capture( GameObjectManager& manager, const float3& center, float32 radius, uint32 maxCount, vector<CapturedObject>& outListTaken ) override;
        [[nodiscard]] bool drive( GameObjectManager& manager, uint64 key, const float3& position ) override;
        void               release( GameObjectManager& manager, uint64 key, const float3& position, const float3& velocity ) override;

        vector<Record>& getMutableRecords() { return _listRecord; }

    private:
        TagContainer        _bodyTags{};
        vector<Record>      _listRecord{};
        vector<uint64>      _listReleasedID{}; ///< 놓은 뒤 아직 범위 안에 있는 것
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
