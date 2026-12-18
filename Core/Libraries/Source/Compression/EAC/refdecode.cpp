/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// Copyright (C) Electronic Arts Canada Inc. 1995-2002.  All rights reserved.

#ifndef __REFREAD
#define __REFREAD 1

#include <string.h>
#include "codex.h"
#include "refcodex.h"

/****************************************************************/
/*  Information Functions                                       */
/****************************************************************/

/* check for reasonable header: */
/* 10fb header */

bool GCALL REF_is(const void *compresseddata)
{
    bool ok=false;
    int packtype=ggetm(compresseddata,2);

    if (packtype==0x10fb ||
     packtype==0x11fb ||
     packtype==0x90fb ||
     packtype==0x91fb)
        ok = true;

    return(ok);
}


/****************************************************************/
/*  Decode Functions                                            */
/****************************************************************/

int GCALL REF_size(const void *compresseddata)
{
    int len=0;
    int packtype=ggetm(compresseddata,2);
    int ssize=(packtype&0x8000)?4:3;

    if (packtype&0x100)     /* 11fb */
    {
        len = ggetm((char *)compresseddata+2+ssize,ssize);
    }
    else                    /* 10fb */
    {
        len = ggetm((char *)compresseddata+2,ssize);
    }

    return(len);
}


int GCALL REF_decode(void *dest, const void *compresseddata, int *compressedsize)
{
    unsigned char *s;
    unsigned char *ref;
    unsigned char *d;
    unsigned char first;
    unsigned char second;
    unsigned char third;
    unsigned char forth;
    unsigned int  run;
    unsigned int  type;
    int          ulen;

    s = (unsigned char *) compresseddata;
    d = (unsigned char *) dest;
    ulen = 0L;

    if (s)
    {
        type = *s++;
        type = (type<<8) + *s++;

        if (type&0x8000) /* 4 byte size field */
        {
            if (type&0x100)                       /* skip ulen */
                s += 4;

            ulen = *s++;
            ulen = (ulen<<8) + *s++;
            ulen = (ulen<<8) + *s++;
            ulen = (ulen<<8) + *s++;
        }
        else
        {
            if (type&0x100)                       /* skip ulen */
                s += 3;

            ulen = *s++;
            ulen = (ulen<<8) + *s++;
            ulen = (ulen<<8) + *s++;
        }

        for (;;)
        {
            first = *s++;
            if (!(first&0x80))          /* short form */
            {
                second = *s++;
                run = first&3;
                while (run--)
                    *d++ = *s++;
                ref = d-1 - (((first&0x60)<<3) + second);
                run = ((first&0x1c)>>2)+3-1;
                do
                {
                    *d++ = *ref++;
                } while (run--);
                continue;
            }
            if (!(first&0x40))          /* int form */
            {
                second = *s++;
                third = *s++;
                run = second>>6;
                while (run--)
                    *d++ = *s++;

                ref = d-1 - (((second&0x3f)<<8) + third);

                run = (first&0x3f)+4-1;
                do
                {
                    *d++ = *ref++;
                } while (run--);
                continue;
            }
            if (!(first&0x20))          /* very int form */
            {
                second = *s++;
                third = *s++;
                forth = *s++;
                run = first&3;
                while (run--)
                    *d++ = *s++;

                ref = d-1 - (((first&0x10)>>4<<16) +  (second<<8) + third);

                run = ((first&0x0c)>>2<<8) + forth + 5-1;
                do
                {
                    *d++ = *ref++;
                } while (run--);
                continue;
            }
            run = ((first&0x1f)<<2)+4;  /* literal */
            if (run<=112)
            {
                while (run--)
                    *d++ = *s++;
                continue;
            }
            run = first&3;              /* eof (+0..3 literal) */
            while (run--)
                *d++ = *s++;
            break;
        }
    }
    if (compressedsize)
        *compressedsize = (int)((char *)s-(char *)compresseddata);
    return(ulen);
}

// GeneralsX @bugfix Meeseeks 15/12/2026 Bounds-checked RefPack decoder to reject truncated/corrupt streams without OOB reads or writes.
int GCALL REF_decode_bounded(void *dest, int destLen, const void *compresseddata, int srcLen, int *compressedsize)
{
    if (!dest || !compresseddata || srcLen < 2 || destLen < 0)
        return 0;

    const unsigned char *sStart = static_cast<const unsigned char *>(compresseddata);
    const unsigned char *s = sStart;
    const unsigned char *sEnd = sStart + srcLen;
    unsigned char *dStart = static_cast<unsigned char *>(dest);
    unsigned char *d = dStart;
    unsigned char *dEnd = dStart + destLen;

    unsigned int type = static_cast<unsigned int>(*s++) << 8;
    type += static_cast<unsigned int>(*s++);

    int ulen = 0;
    const size_t fieldBytes = (type & 0x8000u) ? 4u : 3u;
    if (type & 0x100u)
    {
        if (static_cast<size_t>(sEnd - s) < fieldBytes)
            return 0;
        s += fieldBytes;
    }
    if (static_cast<size_t>(sEnd - s) < fieldBytes)
        return 0;
    for (size_t i = 0; i < fieldBytes; ++i)
        ulen = (ulen << 8) + *s++;

    if (ulen < 0 || ulen > destLen)
        return 0;

    for (;;)
    {
        if (s >= sEnd)
            return 0;
        const unsigned char first = *s++;

        if (!(first & 0x80u)) /* short form */
        {
            if (s >= sEnd)
                return 0;
            const unsigned char second = *s++;
            const unsigned int litRun = first & 3u;
            if (static_cast<size_t>(sEnd - s) < litRun || static_cast<size_t>(dEnd - d) < litRun)
                return 0;
            for (unsigned int i = 0; i < litRun; ++i)
                *d++ = *s++;

            const size_t offset = static_cast<size_t>(((first & 0x60u) << 3) + second) + 1u;
            const unsigned int matchRun = ((first & 0x1cu) >> 2) + 3u;
            if (offset > static_cast<size_t>(d - dStart) || static_cast<size_t>(dEnd - d) < matchRun)
                return 0;
            const unsigned char *ref = d - offset;
            for (unsigned int i = 0; i < matchRun; ++i)
                *d++ = *ref++;
            continue;
        }
        if (!(first & 0x40u)) /* int form */
        {
            if (static_cast<size_t>(sEnd - s) < 2u)
                return 0;
            const unsigned char second = *s++;
            const unsigned char third = *s++;
            const unsigned int litRun = second >> 6;
            if (static_cast<size_t>(sEnd - s) < litRun || static_cast<size_t>(dEnd - d) < litRun)
                return 0;
            for (unsigned int i = 0; i < litRun; ++i)
                *d++ = *s++;

            const size_t offset = static_cast<size_t>(((second & 0x3fu) << 8) + third) + 1u;
            const unsigned int matchRun = (first & 0x3fu) + 4u;
            if (offset > static_cast<size_t>(d - dStart) || static_cast<size_t>(dEnd - d) < matchRun)
                return 0;
            const unsigned char *ref = d - offset;
            for (unsigned int i = 0; i < matchRun; ++i)
                *d++ = *ref++;
            continue;
        }
        if (!(first & 0x20u)) /* very int form */
        {
            if (static_cast<size_t>(sEnd - s) < 3u)
                return 0;
            const unsigned char second = *s++;
            const unsigned char third = *s++;
            const unsigned char forth = *s++;
            const unsigned int litRun = first & 3u;
            if (static_cast<size_t>(sEnd - s) < litRun || static_cast<size_t>(dEnd - d) < litRun)
                return 0;
            for (unsigned int i = 0; i < litRun; ++i)
                *d++ = *s++;

            const size_t offset = static_cast<size_t>((((first & 0x10u) >> 4) << 16) + (static_cast<size_t>(second) << 8) + third) + 1u;
            const unsigned int matchRun = (((first & 0x0cu) >> 2) << 8) + forth + 5u;
            if (offset > static_cast<size_t>(d - dStart) || static_cast<size_t>(dEnd - d) < matchRun)
                return 0;
            const unsigned char *ref = d - offset;
            for (unsigned int i = 0; i < matchRun; ++i)
                *d++ = *ref++;
            continue;
        }
        unsigned int litRun = ((first & 0x1fu) << 2) + 4u; /* literal */
        if (litRun <= 112u)
        {
            if (static_cast<size_t>(sEnd - s) < litRun || static_cast<size_t>(dEnd - d) < litRun)
                return 0;
            for (unsigned int i = 0; i < litRun; ++i)
                *d++ = *s++;
            continue;
        }
        litRun = first & 3u; /* eof (+0..3 literal) */
        if (static_cast<size_t>(sEnd - s) < litRun || static_cast<size_t>(dEnd - d) < litRun)
            return 0;
        for (unsigned int i = 0; i < litRun; ++i)
            *d++ = *s++;
        break;
    }

    if (static_cast<int>(d - dStart) != ulen)
        return 0;
    if (compressedsize)
        *compressedsize = static_cast<int>(s - sStart);
    return ulen;
}

#endif

