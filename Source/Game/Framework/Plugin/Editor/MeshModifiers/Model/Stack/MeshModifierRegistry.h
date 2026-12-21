/**
 * @file MeshModifierRegistry.h
 * @brief 메시 모디파이어 종류의 등록 목록과 등록 매크로 `SW_MESH_MODIFIER` 를 둡니다.
 * @details 모디파이어 .cpp 마다 `SW_MESH_MODIFIER( 클래스, "id", "표시 이름", "카테고리" );` ( 끝에 GPU 종류 번호 인자 ) 한 줄이 정적 등록 객체를 만든다.
 *          등록 객체는 모듈이 내려갈 때 소멸하며 목록에서 빠진다(`EditorExtensionRegistrar` 와 같은 수명). 목록은 이 소스를 컴파일한
 *          바이너리마다 하나다 — 확장 DLL 과, 같은 소스를 직접 컴파일하는 EngineTest 가 각자 가진다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/ModuleObjectRegistrar.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

namespace sw::editor
{
    /** @brief 모디파이어 하나를 만드는 함수입니다. */
    using MeshModifierCreateFn = unique_ptr<MeshModifier> ( * )();

    /**
     * @struct MeshModifierRegistration
     * @brief 모디파이어 종류 하나의 등록 항목입니다. 모듈을 올릴 때 목록에 오르고(`attach`, 등록을 소유하는 구독을 든다) 내리기 전에 그 구독을 놓아 빠집니다(`detach`).
     * @details 만들 때는 링크 때 목록에만 달린다(`ModuleObjectRegistrar`) — 핫 리로드가 새 이미지를 먼저 올려도 옛 이미지의 같은 id 와 부딪히지 않는다.
     */
    struct MeshModifierRegistration final : ModuleObjectRegistrar
    {

        const utf8*          _pID;          ///< 저장 문서의 종류 키입니다(바꾸면 옛 문서를 못 읽는다)
        const utf8*          _pDisplayName; ///< 패널 추가 메뉴의 이름(영문)
        const utf8*          _pCategory;    ///< 패널 추가 메뉴의 묶음(영문)
        MeshModifierCreateFn _pCreateFn;
        optional<uint32>     _gpuKind; ///< GPU 프로그램의 종류 번호(셰이더 `SW_MODIFIER_*`)입니다. 없으면 CPU 전용이거나 하위 스택을 잇는 묶음이다
        /** @brief @p gpuKind 는 번호(`SW_MODIFIER_*`) 또는 `nullopt` 입니다. 정수 리터럴은 `optional` 로 암묵 변환되지 않아 번호 쪽을 따로 받는다. */
        MeshModifierRegistration( const utf8* pID, const utf8* pDisplayName, const utf8* pCategory, MeshModifierCreateFn pCreateFn, uint32 gpuKind );
        MeshModifierRegistration( const utf8* pID, const utf8* pDisplayName, const utf8* pCategory, MeshModifierCreateFn pCreateFn, nullopt_t );
        MeshModifierRegistration( const MeshModifierRegistration& )            = delete;
        MeshModifierRegistration& operator=( const MeshModifierRegistration& ) = delete;

        void attach( const ISubsystemLocator& scope ) override;
        void detach( const ISubsystemLocator& scope ) override;

    private:
        Subscription _subscription; ///< 목록에 오른 등록. 목록이 먼저 사라지면(종료) 구독이 무효가 되어 놓을 것이 없다
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 등록 목록을 읽고 모디파이어를 만드는 도우미입니다. */
    struct MeshModifierRegistry
    {
        /** @brief 지금 올라 있는 등록을 (카테고리, 표시 이름) 순으로 채웁니다. */
        static void getRegistrations( vector<const MeshModifierRegistration*>& outListRegistration );
        /** @brief id 의 등록을 찾습니다. 없으면 nullptr 입니다. */
        static const MeshModifierRegistration* findRegistration( string_view id );
        /** @brief id 로 기본값 모디파이어를 만들고 id · 이름(표시 이름)을 채웁니다. 모르는 id 면 nullptr 입니다. */
        static unique_ptr<MeshModifier> create( string_view id );
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief `SW_MESH_MODIFIER` 가 쓰는 생성 함수입니다. */
    template <typename TModifier>
    unique_ptr<MeshModifier> createMeshModifier()
    {
        return make_unique<TModifier>();
    }
} // namespace sw::editor

/**
 * @brief 모디파이어 종류 하나를 등록합니다. 모디파이어 .cpp 의 `namespace sw::editor` 안, 파일 끝에 한 줄로 둡니다.
 * @param TModifier `MeshModifier` 파생 클래스(기본 생성자 필요)
 * @param pID 저장 문서 키(영문 소문자 · 숫자 · `_`, 전체에서 유일)
 * @param pDisplayName 패널 표시 이름
 * @param pCategory 패널 추가 메뉴 묶음
 * @param gpuKind GPU 프로그램의 종류 번호(`SW_MODIFIER_*`) 또는 CPU 전용 · 묶음이면 `nullopt`. 빼면 컴파일되지 않는다
 */
#define SW_MESH_MODIFIER( TModifier, pID, pDisplayName, pCategory, gpuKind ) \
    SW_MESH_MODIFIER_PRESET( TModifier, pID, pDisplayName, pCategory, &::sw::editor::createMeshModifier<TModifier>, gpuKind )

/**
 * @brief 같은 모디파이어 형식을 시작 값만 바꿔 다른 id 로 하나 더 등록합니다(3ds Max FFD 2x2x2 · 3x3x3 · 4x4x4 처럼). 값만 다른 파생 형식을 만들지 않으려고 둔다.
 * @param Tag 등록 객체 이름의 꼬리(파일 안에서 유일)
 * @param pCreateFn 시작 값을 넣어 모디파이어를 만드는 `MeshModifierCreateFn`
 */
#define SW_MESH_MODIFIER_PRESET( Tag, pID, pDisplayName, pCategory, pCreateFn, gpuKind ) \
    static ::sw::editor::MeshModifierRegistration sw_meshModifierRegistration_##Tag      \
    {                                                                                    \
        pID, pDisplayName, pCategory, pCreateFn, gpuKind                                 \
    }
