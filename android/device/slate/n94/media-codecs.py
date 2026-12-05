#!/usr/bin/env python3
# media-codecs.py REPO AOSP/frameworks/av/media/libstagefright/data/media_codecs_google_video_le.xml
# writes media_codecs_slate_video.xml beside this file (see the comment it puts at its head).
import sys, re
root, src = sys.argv[1], sys.argv[2]
s = open(src).read()


def limit(s, name, count, per_second, why):
    i = s.index('<MediaCodec name="%s"' % name)
    j = s.index('</MediaCodec>', i)
    b = s[i:j]
    b2 = re.sub(r'<Limit name="size" min="2x2" max="\d+x\d+" />', '<Limit name="size" min="2x2" max="864x864" />', b)
    b2 = re.sub(r'<Limit name="block-count" range="1-\d+" />( <!--[^>]*-->)?', '<Limit name="block-count" range="1-%d" />' % count, b2)
    b2 = re.sub(r'<Limit name="blocks-per-second" range="1-\d+" />', '<Limit name="blocks-per-second" range="1-%d" />' % per_second, b2)
    assert b2 != b and b2.count('864x864') == 1 and ('1-%d"' % count) in b2 and ('1-%d"' % per_second) in b2, name
    b2 = b2.replace('>\n', '>\n            <!-- Slate, iPad 2: %s -->\n' % why, 1)
    return s[:i] + b2 + s[j:]


s = limit(s, 'OMX.google.h264.decoder', 1620, 48600,
          'measured on the tablet: 854x480 at 30 frames a second is decoded in time (1620 blocks, 48600 a second); 1280x720 at 30 runs at 16')
s = limit(s, 'OMX.google.vp9.decoder', 920, 27600,
          'measured on the tablet: 640x360 at 30 frames a second (920 blocks, 27600 a second); nothing larger was measured')
a = '<Included>'
assert s.count(a) == 1
s = s.replace(a, '''<!-- Slate OS, Android edition, iPad 2 (K93): AOSP's
     frameworks/av/media/libstagefright/data/media_codecs_google_video_le.xml
     of android-8.1.0_r81 with the limits of the H.264 and VP9 software
     decoders lowered to what this CPU was measured to decode in real time
     (android/device/slate/n94/media-codecs.py writes it).  A player that asks
     what the device can do (ExoPlayer choosing among the renditions of an
     adaptive or live stream) then stays at 480p instead of taking 720p and
     showing a third of its frames.  Nothing is enforced: a file or a
     rendition someone chooses explicitly is still decoded, as fast as it
     goes.  The other codecs are as AOSP has them: not measured here. -->

<Included>''')
open(root + '/android/device/slate/n94/media_codecs_slate_video.xml', 'w').write(s)
print('written')
