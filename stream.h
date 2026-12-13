// 카메라를 켜고 끄는 시점 관리. 카메라와 인코더는 하나뿐이고 시청자 모두가 공유한다.
// 첫 시청자가 PLAY하면 켜고, 마지막 시청자가 나가면 끈다
#pragma once

#include <string>

// 시청자 한 명이 스트림을 쓰기 시작한다. 첫 시청자면 카메라를 켠다. 빈 문자열 = 성공, 그 밖 = 실패 이유
std::string acquireStream();

// 시청자 한 명이 스트림을 다 썼다. 마지막 시청자였으면 카메라를 끈다. acquireStream이 성공했을 때만 부른다
void releaseStream();
