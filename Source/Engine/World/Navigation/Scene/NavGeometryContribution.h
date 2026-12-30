/**
 * @file NavGeometryContribution.h
 * @brief 메시 · 강체로 모양을 알 수 없는 것이 내비메시 베이크 기하를 직접 내는 두 길입니다 — 컴포넌트 종류마다 두는 함수의 레지스트리(`NavGeometryContribution`)와 컴포넌트가 내보내는 인터페이스(`INavGeometrySource`).
 * @details 종류 레지스트리는 위층 컴포넌트(지형 높이장)가 등록합니다. 기하 모으기(`NavGeometryCollector`)는 오브젝트를 훑다가 등록된 종류의 컴포넌트를 만나면 그 함수를 부릅니다. 런타임 베이크와 쿠킹이 같은 길을
 *          지나므로 플레이 전(쿠킹)에도 들어갑니다. 내비게이션(Object 층)은 위층 타입(Environment)을 include 하지 않고, 위층이 자기 .cpp 에서
 *          `SW_NAV_GEOMETRY_CONTRIBUTOR` 한 줄로 등록합니다 — `SW_SCENE_SUBSYSTEM` 와 같은 방향입니다.
 *          언리얼 `INavRelevantInterface::GetNavigationData`(컴포넌트가 내비 기하를 낸다)에 해당합니다.
 *
 *          `INavGeometrySource`(그 오브젝트의 기하를 대신 내는 컴포넌트의 포트, 파괴 오브젝트)와 다른 점: 이것은 종류 단위 규칙이고,
 *          그 오브젝트의 메시 · 강체 기하를 대신하지 않고 더합니다.
 *
 * @note 표는 Engine 이미지 안에서만 채웁니다(핫 리로드 모듈이 등록하면 언로드 뒤 죽은 함수를 가리킨다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TypeInfo;

    class Component;
    class NavMeshGeometry;

    /**
     * @class INavGeometrySource
     * @brief 그리는 메시 · 강체만으로는 모양을 알 수 없는 오브젝트가 베이크 기하를 직접 냅니다(파괴 오브젝트 — 붙어 있는 조각만).
     * @details 이 계약을 내보내는 컴포넌트(`PROPERTY( Interface = INavGeometrySource )`)가 있는 오브젝트는 메시 · 강체를 모으지 않고 이 소스만 씁니다. 모양이 바뀌면
     *          컴포넌트가 `SceneNavigationSubsystem::invalidateArea` 를 부릅니다.
     */
    REFLECT( Interface, Category = "Navigation", DisplayName = "Nav Geometry Source", Tooltip = "Hands the navmesh bake its own geometry in place of the object's meshes and bodies" )
    struct SW_API INavGeometrySource
    {
        REFLECT_BODY();

        virtual ~INavGeometrySource() = default;

        /** @brief 지금 주인의 메시 · 강체 대신 이 소스를 써야 하면 true 입니다(온전한 파괴 오브젝트는 false — 보통 규칙으로 모은다). */
        [[nodiscard]] virtual bool shouldOverrideOwnerGeometry() const = 0;
        /** @brief 월드 공간 기하를 @p outGeometry 에 더합니다(영역 @p area). */
        virtual void collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const = 0;
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `shouldOverrideOwnerGeometry` · `collectNavGeometry` 로 내비 기하 계약을 넘기는 포트입니다. 주인은
     *        `PROPERTY( Interface = INavGeometrySource )` 를 붙인 `NavGeometrySourcePort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보냅니다.
     */
    template <typename TOwner>
    struct NavGeometrySourcePort final : INavGeometrySource
    {
        explicit NavGeometrySourcePort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] bool shouldOverrideOwnerGeometry() const override { return _owner->shouldOverrideOwnerGeometry(); }
        void               collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const override { _owner->collectNavGeometry( outGeometry, area ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };

    /** @brief 컴포넌트 하나의 월드 기하를 @p outGeometry 에 영역 @p area 로 더합니다. @p component 는 등록한 종류(또는 파생)입니다. */
    using NavGeometryContributeFunction = void ( * )( const Component& component, uint8 area, NavMeshGeometry& outGeometry );
    /** @brief 등록한 컴포넌트 종류의 타입 정보입니다(정적 초기화 순서를 피하려고 쓸 때 묻는다). */
    using NavGeometryTypeFunction = const TypeInfo* ( * )();

    /** @struct NavGeometryContribution @brief 등록 줄 하나입니다. 등록한 .cpp 의 정적 저장소에 있습니다. */
    struct NavGeometryContribution
    {
        /** @brief `SW_NAV_GEOMETRY_CONTRIBUTOR` 가 두는 정적 등록자입니다(모듈이 내려가면 뺀다). */
        using AutoRegister = NamedEntryAutoRegister<NavGeometryContribution>;

        static constexpr const utf8* kEntryType = "Nav geometry contributor";

        const utf8*                   _pName; ///< 컴포넌트 종류 이름(한 종류를 두 번 올리면 두 자리와 함께 거절한다)
        NavGeometryTypeFunction       _pGetType;
        NavGeometryContributeFunction _pContribute;

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pGetType != nullptr && _pContribute != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). Engine 이미지의 함수 정적입니다. */
        SW_API static RegistrationList<const NavGeometryContribution>& getEntries();
    };
} // namespace sw

/**
 * @brief 컴포넌트 종류 @p Type 의 베이크 기하 함수 @p function(`NavGeometryContributeFunction`)을 등록합니다(그 기능의 .cpp, 파일 범위, `namespace sw` 안).
 *        @p Type 은 리플렉션 타입이어야 합니다(`TypeCastUtil::findStaticType<Type>()`).
 */
#define SW_NAV_GEOMETRY_CONTRIBUTOR( Type, function ) \
    SW_STATIC_REGISTRATION( NavGeometryContribution, Type, #Type, []() { return ::sw::TypeCastUtil::findStaticType<Type>(); }, function );
