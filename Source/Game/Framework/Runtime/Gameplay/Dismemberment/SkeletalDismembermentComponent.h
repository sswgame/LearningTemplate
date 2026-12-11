/**
 * @file SkeletalDismembermentComponent.h
 * @brief 절단 런타임입니다. 치명적 맞음이 잘라 낼 수 있는 몸 영역에 들면 그 영역을 몸 메시에서 빼고(자른 단면에는 캡을 붙입니다), 떨어진 조각을 자기 강체(볼록 껍질)를 가진
 *        오브젝트로 띄우고, 그 영역의 표면 상태에 피를 올립니다.
 * @details 형상 계산은 `DismemberResult::severRegions`(영역에서 잘린 삼각형 마스크와 캡 둘로)가 하고, 이 컴포넌트는 메시, 포즈, 물리를 연결한다.
 *          1. 유닛의 현재 스킨드 메시(인덱스 없는 삼각형 목록)를 위치로 이어(용접) 위상을 얻고, 몸 영역 테이블(`*.fit.xml` 의 `<Region>`, 본 가중치)로 정점마다 영역을 매긴다.
 *          2. 잘린 삼각형은 유닛 메시에서 빼고(남은 삼각형은 원래 정점 그대로이므로 UV 이음매가 유지된다) 남은 몸 캡을 스킨 정점으로 붙인다(보임 마스크 경로).
 *          3. 떨어진 조각(삼각형과 조각 캡)은 현재 포즈로 CPU 스키닝해 정적 메시로 만들고, 그 정점의 볼록 껍질을 셰이프로 한 동적 강체 오브젝트로 띄운다
 *             (같은 머티리얼, 레이어 `_pieceLayer`, 충격량 = 맞음 방향 × 충격량). 래그돌이 있으면 그 영역 뼈의 바디는 끈다(보이지 않는 바디가 남지 않게 하려는 것이다).
 *          4. 같은 오브젝트 외형(`CharacterAppearanceComponent`)의 표면 상태(머티리얼로 올라가는 그 한 벌)의 그 영역에서 `_severedSurfaceChannel` 을 1 로 설정한다.
 *             절단이 따로 표면 상태를 갖지 않는다(예전에는 아무 머티리얼에도 올라가지 않는 사본에 피를 적었다). 외형의 영역은 몸의 피팅 표 순서이므로
 *             `_regionTablePath` 와 같은 표여야 하고, 외형에 표면 상태가 없거나 영역 수가 다르면 오류로 알린다(데이터를 채운다 — 폴백 없음).
 *          조각은 `Debris` 층이라 움직이는 바디 · 래그돌과 부딪혀 시뮬레이션을 바꾼다. 그래서 상태(`serializeState`)에 셰이프와 자른 순간의 포즈를 싣고, 복원이 그 자리에서
 *          자른 차례로 다시 세운다(`Component::recordDerived` — 리플레이 키의 물리 상태가 그 바디를 (이 컴포넌트, 조각 칸 번호)로 짝짓는다). 조각 메시는 몸 메시가 선 뒤 같은 포즈로 다시 만든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Character/Fit/FitTables.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/DerivedKey.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterSurfaceState;
    class Mesh;
    class SkeletalMeshComponent;
    class ValidationContext;
} // namespace sw

namespace sw
{
    /**
     * @class SkeletalDismembermentComponent
     * @brief 파일 머리말을 참고하세요. 같은 오브젝트의 `SkeletalMeshComponent`(스킨드 메시, 스켈레톤)를 씁니다.
     */
    REFLECT( Category = "Character", DisplayName = "Skeletal Dismemberment", Tooltip = "Severs body regions on fatal hits: hides the triangles, caps the cut and spawns a physics piece" )
    class SW_GAME_API SkeletalDismembermentComponent : public Component
    {
    public:
        REFLECT_BODY();
        static constexpr FormatDesc kStateFormat{ "SDMP" };

        /** @brief 떨어뜨린 조각 하나입니다. 상태 복원이 같은 바디로 다시 세울 값(셰이프 · 자른 순간의 포즈)을 함께 듭니다. */
        struct SeveredPiece
        {
            GameObjectHandle _object{};        ///< 세운 조각 오브젝트(세우지 못했으면 무효 — 차례는 그대로 둔다)
            hashed_string    _region{};        ///< 잘린 영역
            float3           _center{};        ///< 자른 순간의 무게중심(월드). 바디가 처음 서는 자리다
            vector<float3>   _listHullPoint{}; ///< 볼록 껍질 점(무게중심 기준)
            vector<float4x4> _listPalette{};   ///< 자른 순간의 스킨 팔레트. 되돌린 뒤 조각 메시를 같은 포즈로 다시 만든다
            float4x4         _unitWorld{};     ///< 자른 순간의 유닛 월드 행렬
        };

        SkeletalDismembermentComponent();
        ~SkeletalDismembermentComponent() override = default;

        /** @brief `ComponentStateCodec` 계약입니다. 조각의 셰이프 · 포즈를 쓰고, 읽으면 조각을 그 자리에서 같은 차례로 다시 세웁니다(메시는 몸 메시가 선 뒤). */
        SW_DECLARE_STATE_IO_IN_PLACE();

        void onBeginPlay() override;
        /** @brief 되돌린 잘린 영역(`_listSeveredRegion`)이 있으면 몸 메시가 서는 대로 다시 자르고, 되돌린 조각의 메시를 만듭니다. 그 뒤로는 할 일이 없습니다. */
        void onTick( TickContext& context ) override;
        /** @brief 떨어뜨린 조각을 지웁니다. 조각은 몸(시체)과 함께 사라진다 — 적을 걷는 게임(웨이브)에서 조각이 쌓이지 않는다(언리얼 고어 조각의 수명을 시체에 묶는 자리). */
        void onEndPlay() override;
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 맞음 사건을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /**
         * @brief 풀 반환: 처음 자르기 전의 몸 메시를 유닛에 다시 걸고, 떨어뜨린 조각을 지우고, 잘린 영역 목록을 비웁니다.
         * @details 뗀 래그돌 바디는 래그돌 되돌리기가, 잘린 영역의 피는 외형 되돌리기(표면 상태)가 되돌린다 — 그 상태의 주인이다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 몸 영역 테이블 경로를 바꾸고 다시 읽습니다. */
        void setRegionTablePath( string_view path );
        /** @brief 잘라 낼 수 있는 영역 이름들을 정합니다. */
        void setSeverableRegions( const vector<hashed_string>& listRegion ) { _listSeverableRegion = listRegion; }
        /**
         * @brief 영역 하나를 자릅니다(게임 스레드, 틱 밖). 떨어진 조각에 @p impulse 를 줍니다.
         * @return 자른 삼각형이 없거나(이미 잘렸거나 영역이 비었음) 유닛, 메시, 테이블이 없으면 false 를 반환합니다.
         */
        bool severRegion( const hashed_string& region, const float3& impulse );
        /** @brief 뼈가 속한 영역 이름을 반환합니다(테이블의 본 목록 기준). 없으면 빈 이름입니다. */
        hashed_string findRegionOfBone( const hashed_string& bone ) const;
        /** @brief 잘린 영역들입니다. */
        const vector<hashed_string>& getSeveredRegions() const { return _listSeveredRegion; }
        /** @brief 잘린 영역 수입니다. */
        FUNCTION( Watch = "SkeletalDismemberment.SeveredCount", Tooltip = "Body regions severed from the target" )
        uint32 getSeveredCount() const { return static_cast<uint32>( _listSeveredRegion.size() ); }
        /** @brief 같은 오브젝트 몸 메시(`SkeletalMeshComponent`)의 LOD 단계 수(LOD 0 포함)입니다. 자른 뒤에도 원본과 같아야 한다. 몸 메시가 아직 없으면 0 입니다. */
        FUNCTION( Watch = "SkeletalDismemberment.MeshLODCount", Tooltip = "LOD levels of the target's body mesh (LOD 0 included; 0 when it has none yet); a cut keeps the count" )
        uint32 getBodyMeshLODCount() const;
        /** @brief 띄운 조각들입니다(자른 순서). 이 컴포넌트가 끝날 때 함께 지운다. */
        const vector<SeveredPiece>& getPieces() const { return _listPiece; }
        /** @brief 피를 올리는 표면 상태 — 같은 오브젝트 외형의 것입니다. 외형이 없거나 표면 상태가 꺼져 있으면 nullptr 입니다. */
        const CharacterSurfaceState* findSurfaceState() const;
        /** @brief 잘린 영역에 올리는 표면 채널 이름입니다. */
        const hashed_string& getSeveredSurfaceChannel() const { return _severedSurfaceChannel; }
        /** @brief 이름의 영역 번호를 반환합니다(테이블 순서). 표가 없거나 영역이 없으면 없음입니다. */
        optional<uint32> findRegionIndex( const hashed_string& region ) const;
        /** @brief 영역 @p region 의 표면 상태에 오른 잘린 면 채널(`_severedSurfaceChannel`) 값입니다. 표에 없는 영역이거나 외형 표면 상태가 없으면 값이 없다. */
        FUNCTION( Watch = "SkeletalDismemberment.RegionSurfaceValue", Tooltip = "Severed surface channel value of the target's body region named key" )
        optional<float32> findRegionSurfaceValue( const hashed_string& region ) const;

    private:
        /** @brief 치명 사건(`GameObjectEvents::_fatalHitReceived`)의 맞음이 잘라 낼 수 있는 영역의 뼈에 들면 그 영역을 자릅니다. */
        void handleFatalHit( const HitInfo& hit );
        /**
         * @brief 조각 @p inoutPiece 의 오브젝트(강체 · 메시)를 세우고 `_object` 에 적습니다. @p mesh 가 없으면 메시는 몸 메시가 선 뒤 `severCurrentMesh` 가 채운다.
         * @details @p key 는 `_listPiece` 의 칸 번호다(리플레이 키의 짝 열쇠, `Component::recordDerived`).
         */
        void spawnPiece( SeveredPiece& inoutPiece, DerivedKey key, shared_ptr<Mesh> mesh, const float3& impulse );
        /**
         * @brief 유닛이 그릴 메시를 다시 정했습니다(의상 · 외형 조립) — 이미 자른(되돌린 것도) 영역을 새 메시에서도 자릅니다. 조각은 다시 띄우지 않습니다.
         * @details 자르기 전의 몸 메시(`_pIntactMesh`)도 새 메시가 된다 — 풀 반환이 옛 외형을 되돌려 걸지 않는다.
         */
        void handleSkinnedMeshResolved( const SkeletalMeshComponent& unit );
        void loadRegionTable();
        /** @brief 유닛이 지금 그리는 메시에서 잘린 영역을 모두 자르고, 메시가 없는 조각(되돌린 것)에 그 영역의 조각 메시를 겁니다. 이미 이 컴포넌트가 건 메시거나 스킨 메시가 없으면 그대로입니다. */
        void severCurrentMesh( SkeletalMeshComponent& unit );
        /** @brief 자른 영역의 래그돌 바디를 끄고 표면 상태에 피를 올립니다. */
        void applySeveredRegion( uint32 regionIndex );
        /** @brief 되돌린 영역들을 몸에 다시 적용합니다 — 메시 · 래그돌 바디 · 피(틱 밖). */
        void restoreSeveredRegions();
        /** @brief 떨어뜨린 조각 오브젝트를 모두 지웁니다. */
        void destroyPieces();
        /** @brief 영역 표의 영역들입니다. 표를 받지 못했으면 빈 목록입니다. */
        const vector<BodyRegionDef>& getRegions() const;

    private:
        PROPERTY( Category = "Dismemberment", DisplayName = "Region Table", Tooltip = "Body regions (*.fit.xml <Region> rows, bone weights)" )
        AssetRef<FitTables> _regionTablePath;
        PROPERTY( Category = "Dismemberment", DisplayName = "Severable Regions", Tooltip = "Regions a fatal hit may cut off" )
        vector<hashed_string> _listSeverableRegion{};
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Layer", Tooltip = "Collision layer of the severed piece", NameSource = CollisionProfile )
        hashed_string _pieceLayer{ "Debris" };
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Material", Tooltip = "Physics material of the severed piece", NameSource = PhysicsMaterial )
        hashed_string _pieceMaterial{ "Flesh" };
        PROPERTY( Required, Category = "Dismemberment", DisplayName = "Severed Surface Channel", Tooltip = "Surface channel raised on the severed region" )
        hashed_string _severedSurfaceChannel{};
        PROPERTY( Category = "Dismemberment", DisplayName = "Piece Mass", Min = 0.1, Units = kg )
        float32 _pieceMass{ 4.0f };
        PROPERTY( RuntimeState, Category = "Dismemberment", DisplayName = "Severed Regions", Tooltip = "Runtime: regions already cut off, in order" )
        vector<hashed_string> _listSeveredRegion{};

        SharedAssetRef<FitTables> _pRegionTable; ///< 영역 표(공유 캐시의 한 벌). 받지 못했으면 nullptr
        SW_CODEC_STATE vector<SeveredPiece> _listPiece;
        Subscription                        _fatalHitSubscription; ///< 치명 사건 구독(`handleFatalHit`)
        Subscription                        _meshSubscription;     ///< 유닛 메시 사건 구독(`handleSkinnedMeshResolved`)
        SW_TRANSIENT shared_ptr<Mesh> _pIntactMesh;                ///< 자르기 전의 지금 몸 메시(자른 적이 없거나 되돌린 영역을 아직 자르지 않았으면 nullptr) — 풀 반환이 다시 건다
        SW_TRANSIENT shared_ptr<Mesh> _pSeveredMesh;               ///< 이 컴포넌트가 건 잘린 메시(유닛이 이것을 그리면 다시 자를 것이 없다)
        SW_TRANSIENT uint8            _bTableLoaded    : 1;
        SW_TRANSIENT uint8            _bRestorePending : 1; ///< 되돌린 영역의 바디 · 피를 아직 적용하지 않았다
    };
} // namespace sw
