/**
 * @file DomainDirectorComponent.h
 * @brief 영역 선포의 디렉터입니다. 영역을 열고(새 세계 · 제자리), 경계를 지키고, 끝나면 자식부터 접어 참가자를 돌려보냅니다. 씬에 하나 둡니다.
 * @details 새 세계는 하위 레벨을 공간에 떨어뜨려 놓고 참가자를 링크 변환(`GameObjectManager::traverseLink`)으로 옮긴다(언리얼 LoadLevelInstance + 텔레포트). 소속은 규칙(`DomainTree`)이 정하고
 *          카메라가 정하지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Kits/Feature/World/Domain/DomainTree.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class DomainDirectorComponent
     * @brief 파일 머리말 참고. 선언은 게임 코드(`declareDomain`)나 개발 명령 `domain.declare` 로, 거두기는 `closeDomain` · `domain.close` 로 합니다.
     */
    REFLECT( Category = "Domain", DisplayName = "Domain Director", Tooltip = "Declares and runs domains: separate worlds or in-place fields around a caster" )
    class SW_KIT_API DomainDirectorComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup   = TickGroup::PostPhysics; ///< 참가자가 이번 프레임에 움직인 뒤 경계를 본다
        static constexpr float32   kClampInside = 0.98f;                  ///< 나갈 수 없는 경계에서 되돌려 놓는 반경 비율(경계에 걸려 다시 밖으로 판정되지 않게)

        explicit DomainDirectorComponent( GameObject& owner );
        ~DomainDirectorComponent() override;

        void onBeginPlay() override;
        /** @brief 디렉터만 지워지면 연 영역을 모두 닫습니다(참가자를 돌려보내고 하위 레벨을 내린다). 씬 정리 · 모듈 다시 읽기는 지움 표시가 없어 건드리지 않는다. */
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief @p caster 가 영역 @p defID 를 엽니다(게임 스레드 · 틱 밖). 규칙이 거절하면 까닭을 남기고 false 입니다. 새 세계는 하위 레벨을 다 읽은 뒤에 참가자가 옮겨집니다. */
        [[nodiscard]] bool declareDomain( const GameObject& caster, const hashed_string& defID );
        /** @brief 영역 @p serial 과 그 자손을 자식부터 닫습니다(게임 스레드 · 틱 밖). */
        void closeDomain( uint32 serial );

        [[nodiscard]] FUNCTION( DevCommand = "domain.declare", Tooltip = "Let an object declare a domain of the director's catalog" )
        bool declareByName( const hashed_string& casterName, const hashed_string& domainID );
        /** @brief @p casterName 이 연 가장 깊은 영역을 닫습니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "domain.close", Tooltip = "Close the deepest domain an object has declared" )
        bool closeByName( const hashed_string& casterName );

        /** @brief 참가자가 든 영역 수입니다(여는 중은 빼고). */
        FUNCTION( Watch = "Domain.OpenCount", Tooltip = "Domains of the director that participants are in" )
        uint32 countOpenDomains() const;
        /** @brief @p objectName 이 든 가장 깊은 영역의 깊이입니다(바탕 세계 0). 없는 오브젝트면 값이 없습니다. */
        FUNCTION( Watch = "Domain.Depth", Tooltip = "Nesting depth of the domain the object named key is in (0 outside any domain)" )
        optional<int32> findDepth( const hashed_string& objectName ) const;

        const DomainTree& getTree() const { return _tree; }

    private:
        /** @brief 틱 뒤에 영역마다 시전자 · 시한 · 경계 · 읽기를 봅니다. */
        void advance( GameObjectManager& manager );
        /** @brief 미리 읽기를 켠 영역의 씬 파일을 씬 서비스에 청합니다(`SceneSubsystem::preloadScene`, 언리얼 레벨 프리스트리밍 자리). 선포하면 하위 레벨이 캐시에서 읽습니다. */
        void preloadWorlds();
        /** @brief 여는 영역의 참가자를 고르고(새 세계면 옮긴다) `Open` 으로 바꿉니다. */
        void enter( GameObjectManager& manager, DomainState& domain );
        /** @brief 죽은 참가자를 빼고, 경계를 넘은 참가자를 되돌리거나 내보냅니다. */
        void keepInside( GameObjectManager& manager, const DomainState& domain );
        /** @brief 새 세계를 읽었으면 들이고, 읽지 못했으면 영역을 지웁니다. */
        void pollOpening( GameObjectManager& manager, DomainState& domain );
        void close( GameObjectManager& manager, uint32 serial );

        /** @brief 영역 @p serial 이 연 새 세계(하위 레벨)의 이름입니다. */
        static fixed_string<constant::buffer::kMax64> makeSubLevelName( uint32 serial );
        /** @brief @p object 를 절대 자리 @p position 으로 옮깁니다(속도 · 보간 이력 · 카메라 · 내비를 함께 옮기는 링크 길). */
        static void moveTo( GameObjectManager& manager, GameObject& object, const float3& position );
        /** @brief 새 세계의 참가자를 들기 전 자리와 세계로 돌려보냅니다. */
        static void sendBack( GameObjectManager& manager, GameObject& object, const DomainMember& member );

    private:
        PROPERTY( Category = "Domain", DisplayName = "Catalog", Tooltip = "Domain catalog (<DomainCatalog>)", Required )
        AssetRef<DomainCatalog> _catalogPath{};
        PROPERTY( Category = "Domain", DisplayName = "World Origin", Tooltip = "Where the first new world is placed (absolute, meters)" )
        float3 _worldOrigin{ 0.0f, 0.0f, 500.0f };
        PROPERTY( Category = "Domain", DisplayName = "World Spacing", Tooltip = "Distance between new worlds along X", Min = 1.0, Units = m )
        float32 _worldSpacing{ 200.0f };
        PROPERTY( Category = "Domain", DisplayName = "Max Depth", Tooltip = "Domains nested inside each other at most", Min = 1 )
        int32 _maxDepth{ 2 };
        PROPERTY( Category = "Domain", DisplayName = "Max Concurrent", Tooltip = "Domains open at the same time at most", Min = 1 )
        int32 _maxConcurrent{ 4 };

        PROPERTY( RuntimeState )
        DomainTree _tree{};
        PROPERTY( Transient )
        vector<string> _listPreloadScene{}; ///< 미리 읽어 붙들 새 세계 씬(`DomainDef::_bPreload`). 플레이를 시작할 때 카탈로그에서 모은다
        PROPERTY( Transient )
        vector<uint32> _listAdvanceSerial{}; ///< `advance` 가 도는 영역 번호(프레임 그릇)
        PROPERTY( Transient )
        vector<GameObjectHandle> _listLeaving{}; ///< `keepInside` 가 훑은 뒤에 뺄 참가자(프레임 그릇)
        PROPERTY( Transient )
        vector<GameObjectHandle> _listNestedMember{}; ///< 더 깊은 새 세계에 든 참가자(정렬, 프레임 그릇)
        PROPERTY( Transient )
        float32                       _pendingDelta{ 0.0f }; ///< 이번 틱의 게임 시간. 틱 뒤 작업이 시한을 흘린다
        SharedAssetRef<DomainCatalog> _pCatalog;
    };
} // namespace sw
