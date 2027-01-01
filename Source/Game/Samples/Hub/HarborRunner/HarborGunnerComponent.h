/**
 * @file HarborGunnerComponent.h
 * @brief 항구 심부름꾼 미니게임의 도보 총격입니다. 심부름꾼과 밀수꾼이 같은 컴포넌트를 쓰고, 발사 버튼이 있으면 사람이, 없으면 스스로 쏩니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class HarborGunnerComponent
     * @brief 공용 무기 표(`WeaponCatalog`)의 총 한 자루를 든 사람입니다. 사거리 안에 보이는 대상 가운데 가장 가까운 쪽을 저절로 겨눕니다(GTA 3 콘솔판의 자동 조준).
     * @details - 피해: 다른 무기와 같은 맞음 길(`GimmickUtil::applyDamage`)로 대상의 `AbilitySystemComponent` 가 받는다. 쓰러뜨린 수는 퀘스트 일지가 스스로 센다(`Defeat`).
     *          - 쓰러짐: 쓰러짐 태그(`State.Dead`)가 선 동안 애니 그래프의 `Dead` 를 켠다. 고를 수 없는 동안(쓰러짐 · 숨음)은 쏘지 않는다. 체력을 되돌리면 다시 선다.
     *          - 쏜 모습: 총구 섬광(`_flashPrefab`)과 탄도선(`_tracerPrefab`)을 하나씩 풀에서 꺼내 잠깐 보인다. 색 · 두께는 탄 표의 `tracerColor` · `tracerWidth` 다.
     *          - 틱은 버튼만 읽고, 대상 고르기 · 발사는 남의 오브젝트를 읽고 쓰므로 틱 뒤에 한다.
     */
    REFLECT( Category = "Hub", DisplayName = "Harbor Gunner", Tooltip = "Person on foot with one gun from the shared weapon table; aims at the nearest visible target" )
    class HarborGunnerComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;

        explicit HarborGunnerComponent( GameObject& owner );
        ~HarborGunnerComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 다음 걸음에 총을 새로 들어 탄창 · 예비탄을 처음 값으로 채웁니다(새 심부름 · 되살아남). */
        void rearm() { _bArmed = SW_FALSE; }

        FUNCTION( Watch = "HarborGunner.Ammo", Tooltip = "Rounds the gunner on target has left (magazine and reserve)" )
        int32 getAmmo() const { return _weapon.getMagazineAmmo() + _weapon.getReserveAmmo(); }

    private:
        /** @brief 총의 시간을 흘리고, 쏠 까닭이 있으면 대상을 골라 한 발 쏩니다(틱 뒤). */
        void step( GameObjectManager& manager );
        /** @brief 무기 표의 총을 듭니다. 상태에서 되살린 총이면 탄은 그대로 두고 정의만 다시 묶습니다. 표에 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool bindWeapon();
        /** @brief @p eye 에서 사거리 안에 보이는 가장 가까운 대상을 고릅니다. 없으면 nullptr 입니다. */
        const GameObject* pickTarget( const GameObjectManager& manager, const float3& eye );
        /** @brief 쓰러짐 태그를 애니메이터의 `Dead` 매개변수로 옮깁니다(애니메이터가 없으면 아무것도 하지 않습니다). */
        void updateDownedPose();
        /** @brief 총구 @p muzzle 에 섬광을, @p muzzle → @p end 에 탄도선을 보입니다. */
        void showShot( GameObjectManager& manager, const float3& muzzle, const float3& end );

    private:
        PROPERTY( Required, Category = "Gun", DisplayName = "Weapon", Tooltip = "Weapon id in the shared weapon table" )
        CatalogKey<WeaponDef> _weaponID{};
        PROPERTY( Required, Category = "Gun", DisplayName = "Target Tags", Tooltip = "Objects with all of these tags are shot at" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Gun", DisplayName = "Fire Button", Tooltip = "Pawn button that fires; empty = fires on its own while a target is visible" )
        hashed_string _fireButton{};
        PROPERTY( Category = "Gun", DisplayName = "Aim Range", Min = 0.0, Units = m, Tooltip = "Targets farther than this are not picked", Meta = "Shape=None" )
        float32 _aimRange{ 18.0f };
        PROPERTY( Category = "Gun", DisplayName = "Eye Height", Min = 0.0, Units = m, Tooltip = "Height of the eye and the aimed chest above the feet" )
        float32 _eyeHeight{ 1.4f };
        PROPERTY( Category = "Gun", DisplayName = "Reserve Ammo", Min = 0, Tooltip = "Reserve rounds when the gun is drawn" )
        int32 _reserveAmmo{ 48 };
        PROPERTY( Category = "Gun", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the bullet spread" )
        uint32 _seed{ 1 };
        PROPERTY( Required, Category = "Shot", DisplayName = "Flash Prefab", Tooltip = "Pooled muzzle flash (mesh and shooter effect)" )
        AssetRef<PrefabAsset> _flashPrefab{};
        PROPERTY( Required, Category = "Shot", DisplayName = "Tracer Prefab", Tooltip = "Pooled unit box stretched from the muzzle to the aimed point" )
        AssetRef<PrefabAsset> _tracerPrefab{};
        PROPERTY( Category = "Shot", DisplayName = "Effect Time", Min = 0.0, Units = s, Tooltip = "How long the flash and the tracer show" )
        Duration _effectTime{ Duration::fromMilliseconds( 60 ) };
        PROPERTY( Category = "Shot", DisplayName = "Muzzle Distance", Min = 0.0, Units = m, Tooltip = "Muzzle in front of the eye along the aim" )
        float32 _muzzleDistance{ 0.5f };

        PROPERTY( RuntimeState )
        WeaponState _weapon{};
        PROPERTY( NoSave )
        PrefabPool _flashPool;
        PROPERTY( NoSave )
        PrefabPool _tracerPool;
        PROPERTY( NoSave )
        MaterialTintCache _tintCache;
        PROPERTY( NoSave )
        GameSeconds _frameTime{ 0.0f }; ///< 이번 틱의 시간(틱 뒤 `step` 이 읽는다)
        PROPERTY( RuntimeState )
        uint8 _bArmed : 1; ///< 총을 들었다(내려가 있으면 다음 걸음이 새로 든다)
        PROPERTY( NoSave )
        uint8 _bHeld : 1; ///< 발사 버튼을 누르고 있다
        PROPERTY( NoSave )
        uint8                  _bPressed : 1; ///< 이번 틱에 발사 버튼이 눌렸다
        [[maybe_unused]] uint8 _reserved : 5;
        PROPERTY( NoSave )
        GameSoundQueue _soundQueue; ///< 이번 걸음에 총이 낸 소리
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged; ///< 걸음마다 쓰는 버퍼(아래도)
        PROPERTY( NoSave )
        vector<InteractionCandidate> _listCandidate;
    };
} // namespace sw
