/**
 * @file MaterialGlobals.h
 * @brief 모든 머티리얼 셰이더가 함께 읽는 값입니다(FrameCB `g_MaterialGlobal*` — 언리얼 Material Parameter Collection 의 유니폼 버퍼, 유니티 `Shader.SetGlobalVector` 자리).
 * @details 머티리얼마다 같은 값을 자기 원소에 들고 있으면 값 하나가 바뀔 때 그 머티리얼 수 · 인스턴스 수만큼 사본을 다시 만들고 올린다(날씨 · 바람 시간이 그랬다).
 *          여기 있는 값은 패킷이 한 벌 실어 프레임 상수에 한 번 쓴다 — 바꾸는 비용이 머티리얼 수와 무관하다.
 *          값을 더하는 곳은 셰이더와 함께 읽는 목록 하나다(`shared/binding/engine_constants.hlsli` 의 전역 머티리얼 값 목록 — 파라미터 묶음이 먹이면 묶음 목록, 씬이 모으면 씬 목록).
 *          열거 `MaterialGlobal`, 값 칸, 엔진 상수 `EngineConstant::MaterialGlobal<이름>`, 셰이더 필드, 프레임 시드의 쓰기가 그 줄에서 나온다.
 *          묶음이 먹이는 값은 데이터가 적는 열거 `MaterialGlobalSlot` 에도 열거자를 더한다(빠뜨리면 컴파일이 멈춘다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/VectorMath.h"

#include "shared/binding/engine_constants.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 전역 머티리얼 값 하나입니다(`MaterialGlobals::_arrValue` 의 칸, FrameCB `g_MaterialGlobal<열거자>`). 차례는 파라미터 묶음이 먹이는 값 → 씬이 모으는 값이다. */
    ENUM()
    enum class MaterialGlobal : uint8
    {
    // 서식기는 쉼표 없이 이어진 목록 호출을 한 식의 이어 쓴 줄로 들여 쓴다(끝 열거자까지).
    // clang-format off
#define SW_MATERIAL_GLOBAL_ENUMERATOR( name ) name,
        SW_MATERIAL_COLLECTION_GLOBALS( SW_MATERIAL_GLOBAL_ENUMERATOR )
        SW_MATERIAL_SCENE_GLOBALS( SW_MATERIAL_GLOBAL_ENUMERATOR )
#undef SW_MATERIAL_GLOBAL_ENUMERATOR
        Count,
        // clang-format on
    };

    /**
     * @brief 파라미터 묶음(`*.matparams.xml`)의 값이 먹이는 전역 값입니다(`MaterialParameterCollectionEntryDef::_global`). `None` 뒤는 묶음 목록(`SW_MATERIAL_COLLECTION_GLOBALS`)의 줄 그대로다.
     * @details 열거자를 목록으로 펴지 않고 적는다. 데이터가 이 값을 글로 적는데(`_global="Weather"`), 데이터 이름 검사(`rename-symbol --verify`)는 다른 파일의 목록 매크로를
     *          펴지 않아 편 열거의 값을 모두 "값이 아니다" 로 본다. 목록에 줄을 더하고 여기를 빠뜨리면 아래 단언이 컴파일을 멈춘다.
     */
    ENUM()
    enum class MaterialGlobalSlot : uint8
    {
        None,    ///< 전역이 아니다 — 머티리얼 프로퍼티가 이름으로 묶는다
        Weather, ///< `MaterialGlobal::Weather`
        Rain,    ///< `MaterialGlobal::Rain`
    };

    /** @struct MaterialGlobals @brief 한 프레임의 전역 머티리얼 값입니다(파일 머리말 참고). */
    struct MaterialGlobals
    {
        /** @brief 셰이더가 보는 식생을 눕히는 구의 수입니다(`MaterialGlobal::FoliageInfluencer0` 부터 이어진 칸, 상수 `g_MaterialGlobalFoliageInfluencer0..3`). */
        static constexpr uint32 kFoliageInfluencerCount = 4;
        static_assert( static_cast<uint32>( MaterialGlobal::FoliageInfluencer3 ) - static_cast<uint32>( MaterialGlobal::FoliageInfluencer0 ) + 1u == kFoliageInfluencerCount,
                       "식생을 눕히는 구의 열거자 수가 kFoliageInfluencerCount 와 다르다" );

#define SW_MATERIAL_GLOBAL_BIT( name ) | ( 1u << static_cast<uint32>( MaterialGlobal::name ) )
        /** @brief 파라미터 묶음이 먹여야 하는 값의 비트(1 << `MaterialGlobal`)입니다. 엔진 기본 묶음이 이 값을 모두 대야 한다(`MaterialParameterCollection::writeGlobals`). */
        static constexpr uint32 kCollectionGlobalMask = 0u SW_MATERIAL_COLLECTION_GLOBALS( SW_MATERIAL_GLOBAL_BIT );
#undef SW_MATERIAL_GLOBAL_BIT

        EnumArray<MaterialGlobal, float4> _arrValue{}; ///< 값마다의 뜻은 목록 줄의 주석(engine_constants.hlsli)

        /** @brief 묶음의 전역 칸 @p slot(`None` 이 아니다)이 먹이는 값입니다. 두 열거가 묶음 목록의 같은 줄에서 나와 `None` 한 칸만 어긋난다. */
        [[nodiscard]] static constexpr MaterialGlobal getGlobal( MaterialGlobalSlot slot ) { return static_cast<MaterialGlobal>( static_cast<uint32>( slot ) - 1u ); }

        /** @brief 식생을 눕히는 구 @p slot 번째(`kFoliageInfluencerCount` 미만) 칸입니다 — xyz 중심, w 반지름(0 이면 빈 칸, `FoliageInfluencerComponent::collectNearest`). */
        [[nodiscard]] float4&       getFoliageInfluencer( uint32 slot ) { return _arrValue[getFoliageInfluencerKey( slot )]; }
        [[nodiscard]] const float4& getFoliageInfluencer( uint32 slot ) const { return _arrValue[getFoliageInfluencerKey( slot )]; }

        /**
         * @brief 지난번 그린 값 @p previous 와 이번 값 @p current 로 화면 속도가 쓸 지난 환경 시간을 고릅니다(FrameCB `g_PreviousEnvironmentTime`).
         * @details 정점 변형(바람)의 지난 위치를 이 시간으로 다시 푼다(언리얼 WPO 머티리얼이 PrevFrameGameTime 으로 지난 변형을 푸는 자리). 처음 그리는 프레임(지난 시간 0)과
         *          시간이 뒤로 간 프레임(씬 교체)은 지난 자리가 없어 이번 시간을 돌려주고, 바람 속도는 0 이 된다(`g_PreviousViewProj` 가 처음 · 컷 프레임에 이번 행렬인 것과 같다).
         */
        [[nodiscard]] static float32 selectPreviousEnvironmentTime( const MaterialGlobals& previous, const MaterialGlobals& current )
        {
            const float32 previousTime = previous._arrValue[MaterialGlobal::Environment]._w;
            const float32 currentTime  = current._arrValue[MaterialGlobal::Environment]._w;
            return ( 0.0f < previousTime && previousTime <= currentTime ) ? previousTime : currentTime;
        }

    private:
        [[nodiscard]] static constexpr MaterialGlobal getFoliageInfluencerKey( uint32 slot )
        {
            SW_CHECK_INDEX( slot, kFoliageInfluencerCount );
            return static_cast<MaterialGlobal>( static_cast<uint32>( MaterialGlobal::FoliageInfluencer0 ) + slot );
        }
    };
    // 묶음 목록의 줄마다 MaterialGlobalSlot 의 열거자가 같은 차례로 있는지 확인한다(줄을 더하고 열거자를 빠뜨리거나 차례가 어긋나면 여기서 멈춘다).
#define SW_MATERIAL_GLOBAL_SLOT_ASSERT( name ) static_assert( MaterialGlobals::getGlobal( MaterialGlobalSlot::name ) == MaterialGlobal::name, "MaterialGlobalSlot 은 None 뒤에 MaterialGlobal 의 앞쪽(묶음 목록)을 그대로 잇는다" );
    SW_MATERIAL_COLLECTION_GLOBALS( SW_MATERIAL_GLOBAL_SLOT_ASSERT )
#undef SW_MATERIAL_GLOBAL_SLOT_ASSERT
} // namespace sw
