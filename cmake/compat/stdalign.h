/* MSVC compat: C11 stdalign.h shim */
#ifndef VIDEO_PLAYER_STDALIGN_H
#define VIDEO_PLAYER_STDALIGN_H

#if !defined(__cplusplus) && !defined(alignas)
#define alignas _Alignas
#define alignof _Alignof
#endif

#ifndef __STDC_VERSION_STDALIGN_H__
#define __STDC_VERSION_STDALIGN_H__ 201907L
#endif

#endif
