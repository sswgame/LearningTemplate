/**
 * @file StatefulComponentAutoRegister.h
 * @brief 컴포넌트 타입 하나의 상태 코덱을 모든 게임에 올리는 정적 등록입니다. 컴포넌트를 정의한 .cpp 만 포함합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl" // 등록하는 .cpp 들이 이 헤더로 매니저 템플릿을 받는다

namespace sw
{
    /**
     * @class StatefulComponentAutoRegister
     * @brief @p TComponent 의 `serializeState` / `readState` 를 코덱 한 줄(`ComponentStateCodec`)로 엔진 코덱 표에 올리는 정적 등록입니다. 컴포넌트를 정의한 .cpp 에 하나 둡니다. 약속은 `ComponentStateCodec::make` 가 본다.
     * @details 상태 코덱은 세이브 · 핫 리로드 · 스트리밍 셀 · 씬 전환이 함께 쓴다. 게임마다 한 줄씩 넣으면 빠뜨린 게임만 그 상태를 조용히 잃으므로 타입을 정의한 쪽이 한 번 등록한다.
     *          층이 위인 컴포넌트(Actor 의 카메라 디렉터)도 기반 층(Foundation)의 게임 인스턴스가 include 하지 않고 올라온다.
     *          게임 모듈의 타입도 이것을 쓴다. 모듈을 올린 쪽이 등록을 붙이고 내리기 전에 떼므로(`ModuleObjectAutoRegister`) 핫 리로드에서 옛 모듈의 줄이 남지 않는다.
     *          기반 형식의 줄이 파생도 싣는다. 파생에 줄을 더하면 같은 상태가 두 번 실린다.
     *          상태에서 다시 세우는 오브젝트(디렉터의 적 · 외형 부품)는 세울 때 파생으로 적혀(`Component::recordSpawnedChild`) 씬 섹션에 실리지 않으므로 상태를 실을 때 걷지 않는다.
     */
    template <typename TComponent>
    class StatefulComponentAutoRegister final
    {
    public:
        explicit StatefulComponentAutoRegister( const utf8* pTypeName, source_location site = source_location::current() ) noexcept // 정적 등록자 계약(`StaticAutoRegisterSite`)
            : _codec{ ComponentStateCodec::make<TComponent>( pTypeName ) }
            , _autoRegister{ &_codec, site }
        {
        }

        StatefulComponentAutoRegister( const StatefulComponentAutoRegister& )            = delete;
        StatefulComponentAutoRegister& operator=( const StatefulComponentAutoRegister& ) = delete;

    private:
        ComponentStateCodec               _codec;        ///< 표에 오르는 줄(이 등록자와 수명이 같다)
        ComponentStateCodec::AutoRegister _autoRegister; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
