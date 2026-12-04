"""tool_policy 훅의 진입점. 주 스크립트는 바이트코드 캐시(__pycache__)를 쓰지 않아 호출마다 다시 컴파일한다(3 ms 남짓). 모듈로 들여 캐시를 쓰게 한다."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # -I 는 스크립트 폴더를 sys.path 에 넣지 않는다
import tool_policy  # noqa: E402

sys.exit(tool_policy.main())
