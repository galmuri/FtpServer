//{{NO_DEPENDENCIES}}
// resource.h - FtpServer.rc 에서 사용
//
#define IDI_RUN                 101
#define IDI_STOP                102
#define IDI_RUN_CONN           103
#define IDI_RUN_XFER           104
#define IDI_T_SETTINGS          110
#define IDI_T_USERS             111
#define IDI_T_USER              112
#define IDI_T_USEROFF           113
#define IDI_T_ACTIVITY          114
#define IDI_T_SESSIONS          115
#define IDI_T_LOG               116

#define IDR_MAINMENU            150
#define IDR_TRAYMENU            151

#define IDD_PAGE_SERVER         201
#define IDD_PAGE_SETTINGS       202
#define IDD_PAGE_USERS          203
#define IDD_PAGE_USER           204
#define IDD_UTAB_ACCOUNT        205
#define IDD_UTAB_DIRS           206
#define IDD_UTAB_IP             207
#define IDD_UTAB_LIMITS         208
#define IDD_PAGE_SESSIONS       209
#define IDD_PAGE_LOG            210
#define IDD_INPUT               211
#define IDD_NEWUSER             212
#define IDD_SETUP               213
#define IDD_VPATH               214
#define IDD_GEOPICK             215
#define IDD_GEOREC              216

// 공통
#define IDC_PAGE_TITLE          1000
#define IDC_APPLY               1001
#define IDC_REVERT              1002

// 서버 페이지
#define IDC_SRV_STATE           1010
#define IDC_SRV_START           1011
#define IDC_SRV_STOP            1012
#define IDC_SRV_INFO            1013
#define IDC_SRV_OPENROOT        1014
#define IDC_SRV_OPENLOG         1015

// 설정 페이지
#define IDC_SET_PORT            1020
#define IDC_SET_BINDIP          1021
#define IDC_SET_MAXSESS         1022
#define IDC_SET_IDLE            1023
#define IDC_SET_PASVMIN         1024
#define IDC_SET_PASVMAX         1025
#define IDC_SET_PASVIP          1026
#define IDC_SET_HAMMER_N        1027
#define IDC_SET_HAMMER_MIN      1028
#define IDC_SET_AUTOSTART       1029
#define IDC_SET_STARTMIN        1030
#define IDC_SET_RUNLOGON        1031
#define IDC_SET_LOGFILE         1032
#define IDC_SET_UTF8            1033
#define IDC_SET_HIDDEN          1034
#define IDC_SET_WELCOME         1035
#define IDC_SET_ROOT            1036
#define IDC_SET_ROOT_BROWSE     1037
#define IDC_SET_TLS             1140
#define IDC_SET_TLSREQ          1141
#define IDC_SET_TLSINFO         1142
#define IDC_SET_TLSSELECT       1143
#define IDC_SET_TLSNEW          1144
#define IDC_SET_TLSVER          1145
#define IDC_SET_SVC             1190
#define IDC_SET_SVCINFO         1191
#define IDC_SET_GEO             1192
#define IDC_SET_GEO_DENY        1193
#define IDC_SET_GEO_ALLOW       1194
#define IDC_SET_GEO_AUTO        1195
#define IDC_SET_GEO_UPD         1196
#define IDC_SET_GEO_INFO        1197
#define IDC_SET_GEO_DENYPICK    1198
#define IDC_SET_GEO_ALLOWPICK   1199
#define IDC_SET_GEO_REC         1200
#define IDC_GEOPICK_FILTER      1201
#define IDC_GEOPICK_LIST        1202
#define IDC_GEOPICK_COUNT       1203
#define IDC_GEOPICK_CLEAR       1204
#define IDC_GEOREC_LIST         1205
#define IDC_GEOREC_REFRESH      1206
#define IDC_GEOREC_AUTO         1207
#define IDC_GEOREC_CLEAR        1208
#define IDC_GEOREC_ADDDENY      1209
#define IDC_GEOREC_ADDALLOW     1210

// 사용자 목록 페이지
#define IDC_USERS_LIST          1040
#define IDC_USERS_ADD           1041
#define IDC_USERS_COPY          1042
#define IDC_USERS_DEL           1043

// 사용자 페이지
#define IDC_USER_TAB            1050

// 계정 탭
#define IDC_ACC_DISABLED        1060
#define IDC_ACC_NAME            1061
#define IDC_ACC_PASS            1062
#define IDC_ACC_HOME            1063
#define IDC_ACC_BROWSE          1064
#define IDC_ACC_PASSNOTE        1065

// 디렉터리 접근 탭
#define IDC_DIR_LIST            1070
#define IDC_DIR_ADD             1071
#define IDC_DIR_EDIT            1072
#define IDC_DIR_DEL             1073
#define IDC_DIR_UP              1074
#define IDC_DIR_DOWN            1075
#define IDC_DIR_FULL            1076
#define IDC_DIR_READONLY        1077
#define IDC_DIR_FREAD           1080
#define IDC_DIR_FWRITE          1081
#define IDC_DIR_FAPPEND         1082
#define IDC_DIR_FDELETE         1083
#define IDC_DIR_DLIST           1084
#define IDC_DIR_DCREATE         1085
#define IDC_DIR_DREMOVE         1086
#define IDC_DIR_INHERIT         1087

// IP 접근 탭
#define IDC_IP_LIST             1090
#define IDC_IP_RULE             1091
#define IDC_IP_ALLOW            1092
#define IDC_IP_DENY             1093
#define IDC_IP_DEL              1094
#define IDC_IP_UP               1095
#define IDC_IP_DOWN             1096

// 제한 탭
#define IDC_LIM_MAXSESS         1100
#define IDC_LIM_IDLE            1101
#define IDC_LIM_DL              1102
#define IDC_LIM_UL              1103

// 세션 페이지
#define IDC_SESS_LIST           1110
#define IDC_SESS_KICK           1111
#define IDC_SESS_COUNT          1112

// 로그 페이지
#define IDC_LOG_EDIT            1120
#define IDC_LOG_CMD             1121
#define IDC_LOG_REPLY           1122
#define IDC_LOG_CLEAR           1123
#define IDC_LOG_OPENDIR         1124

// 입력 대화상자
#define IDC_INPUT_LABEL         1130
#define IDC_INPUT_EDIT          1131

// 메뉴 명령
/* 그룹 / 새 사용자 (v1.2) */
#define IDC_ACC_GROUP           1146
#define IDC_ACC_GROUPLBL        1147
#define IDC_ACC_NAMELBL         1148
#define IDC_ACC_PASSLBL         1149
#define IDC_NU_NAME             1150
#define IDC_NU_GROUP            1151
#define IDC_NU_HOME             1152
#define IDC_NU_BROWSE           1153
#define IDC_ACC_HOMELBL         1154
#define IDC_ACC_HOMENOTE        1155
#define IDC_ACC_GROUPNOTE       1156
#define IDC_LIM_NOTE            1157
#define IDC_SET_SIGNON          1158
#define IDC_SET_SIGNON_BROWSE   1159
#define IDC_SET_SIGNON_TEST     1160
#define IDC_SU_ROOT             1161
#define IDC_SU_BROWSE           1162
#define IDC_SU_ANAME            1163
#define IDC_SU_APASS            1164
#define IDC_SU_UNAME            1165
#define IDC_SU_UPASS            1166
#define IDC_SU_PLAN             1167
#define IDC_SU_GREET            1168
#define IDC_SET_VP_LIST         1169
#define IDC_SET_VP_ADD          1170
#define IDC_SET_VP_EDIT         1171
#define IDC_SET_VP_DEL          1172
#define IDC_VP_PHYS             1173
#define IDC_VP_PHYS_BROWSE      1174
#define IDC_VP_MAP              1175
#define IDC_VP_MAP_BROWSE       1176
#define IDC_VP_NAME             1177
#define IDC_SU_VPLIST           1178
#define IDC_SU_VPADD            1179
#define IDC_SU_VPRENAME         1180
#define IDC_SU_VPUSER           1181
#define IDC_VP_MAPLBL           1182

#define IDM_START               40001
#define IDM_STOP                40002
#define IDM_OPENROOT            40003
#define IDM_HIDE                40004
#define IDM_EXIT                40005
#define IDM_NEWUSER             40010
#define IDM_COPYUSER            40011
#define IDM_DELUSER             40012
#define IDM_NEWGROUP            40013
#define IDM_SETUP               40014
#define IDM_SERVICE             40015
#define IDM_BACKUP              40016
#define IDM_RESTORE             40017
#define IDM_UPDATE              40018
#define IDM_ROLLBACK            40019
#define IDM_VIEW_SESS           40020
#define IDM_VIEW_LOG            40021
#define IDM_VIEW_SETTINGS       40022
#define IDM_ABOUT               40030
#define IDM_TRAY_OPEN           40040

#ifdef APSTUDIO_INVOKED
#ifndef APSTUDIO_READONLY_SYMBOLS
#define _APS_NEXT_RESOURCE_VALUE        215
#define _APS_NEXT_COMMAND_VALUE         40050
#define _APS_NEXT_CONTROL_VALUE         1183
#define _APS_NEXT_SYMED_VALUE           300
#endif
#endif
