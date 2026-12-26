# Asset GUID

리소스 참조 `guid:<32자>` 가 어느 에셋인지 그 자리에서 보여 주는 VS Code 확장입니다.

## 쓰는 법

| 무엇 | 어디 | 하는 일 |
| --- | --- | --- |
| 호버 | `guid:…` 위 | 도메인과 상대 경로를 보입니다. 경로를 누르면 파일이 열립니다. 임포트 산출물은 원본 경로도 보입니다 |
| 정의로 이동 | `guid:…` 에서 `F12` · `Ctrl+클릭` | 그 파일을 엽니다 |
| 줄 끝 글 | `guid:…` 가 있는 줄 | `engine/ui/a.ui.xml` 처럼 도메인부터 적은 경로를 흐린 글로 보입니다. 참조가 여럿이면 `\|` 로 나눕니다 |
| `Asset GUID: Search Assets by GUID or Path` | 명령 팔레트 | 경로나 GUID 로 에셋을 찾습니다. `Enter` 는 열기, 줄 오른쪽 단추는 `guid:` 참조 복사입니다 |

- 어느 `.meta` 에도 없는 GUID 는 `Unknown GUID`(줄 끝 글은 `unknown GUID`)입니다. 비슷한 것을 추측하지 않습니다.
- 여러 에셋이 같은 GUID 를 쓰면 모두 보입니다(줄 끝 글은 `=` 로 잇습니다).
- 산출물 표에는 있는데 파일이 아직 없으면 `not on disk` 로 적고 링크를 걸지 않습니다.

## 설정

- `assetGuid.showPaths` — 줄 끝 글을 켭니다(기본 켜짐). 언어별로 덮어쓸 수 있습니다(`"[json]": { "assetGuid.showPaths": false }`).

## 설치

저장소 루트에서 돌린 뒤 VS Code 창을 다시 읽습니다(`Developer: Reload Window`). Node.js · npm 은 필요 없습니다.

```bash
py -3 -m Scripts vscode-extension install Tools/asset-guid
```

`package` 는 설치하지 않고 `Tools/asset-guid/dist/asset-guid-<판>.vsix` 만 씁니다.

## 색인

- 읽는 것은 에셋 곁의 `<파일>.meta` 와, 임포트 원본 `.meta` 의 `_listOutput` 줄(산출물의 결정적 id)입니다. 도메인과 콘텐츠 뿌리는 `Config/Build/ContentFolders.json`, 산출물 자리는 `Config/Dev/AssetIdentity.json` 에서 읽습니다. 색인 코드는 확장 `shader-assist` 와 함께 쓰는 `Tools/vscode-shared` 에 있고, 테스트 · 패키징이 이 확장의 `node_modules` 로 베낍니다. 규칙의 정본은 `Scripts/common/content_layout.py` 와 `Scripts/assets/asset_guid.py` 입니다.
- 작업 폴더에 `ContentFolders.json` 이 있을 때만 켜지고, `guid:` 가 있는 파일이나 검색 명령을 처음 열 때 읽습니다. 그 뒤에는 바뀐 `.meta` 만 다시 읽습니다.
- 색인한 GUID 수 · 중복 수 · 읽지 못한 `.meta` 는 출력 창 `Asset GUID` 에 나옵니다.

## 테스트

```bash
py -3 -m Scripts vscode-extension test Tools/asset-guid                 # 단위 테스트(이 저장소의 .meta 전부를 푸는 것 포함)
py -3 -m Scripts vscode-extension test --integration Tools/asset-guid   # + 격리된 VS Code 에서 호버 · 정의 · 줄 끝 글 · 파일 감시 · 검색
```

## 알려진 한계

- 작업 폴더 밖의 파일과 diff 의 옛 쪽(`git:` 문서)에서는 동작하지 않습니다.
- `redirects.xml` 의 정체성 대체 줄(`asset-ids --redirect`)은 따라가지 않아 합쳐서 지운 GUID 는 `Unknown GUID` 로 보입니다. 지금 저장소에는 이 표가 없습니다.
- 표에 줄이 없는 산출물은 모르는 GUID 입니다. 임포트가 표를 쓰면 풀립니다.
- VS Code 창이 막 떠 파일 감시가 시작되기 전에 바뀐 `.meta` 는 놓칠 수 있습니다. 창을 다시 읽으면 됩니다.
