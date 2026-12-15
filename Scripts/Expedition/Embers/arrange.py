"""Orchestrate the nine looping cues, with identical piano takes in each field pair."""
from score import Score, NOTES

TITLES = {
    'Camp': '炉边的守夜人',
    'Workshop_Exploration': '穿过余火之门',
    'Workshop_Encounter': '砧上的星火',
    'Workshop_Guardian': '石心醒转',
    'Depths_Exploration': '冰下的钟声',
    'Depths_Encounter': '逆雪而行',
    'Depths_Guardian': '霜冠倾覆',
    'Critical': '最后一息',
    'Settlement': '归途有灯',
}


def quiet(returning=False):
    s = Score('ash light home' if returning else 'hearth sparks light vow', 80, seed=12)
    for i, (notes, bar) in enumerate(s.bars):
        j = i % 8
        section = i // 8
        lift = (.90, .98, 1.08, .89)[section] * (.88 if j == 7 else 1)
        if returning:
            lift *= (.92, 1, .78)[section]
        # Leave the first eight bars completely solo. A cello shadows the next phrase.
        s.tune(i, .88 * lift, harmony=(0, .31, .45, .32)[section], slow=True)
        pattern = ('012.4.32', '01234321', '01235432', '0132.432')[section]
        if j == 7:
            pattern = '012.3...' if section != 2 else '0123432.'
        elif j in (1, 5):
            pattern = ('013.2..1', '01324312', '01345432', '012.4.32')[section]
        s.roll(i, pattern, .435 * lift, 1.14, True)
        if section and not (returning and section == 2):
            s.play('cello', i*4 - .1, notes[2], 4.1, .18 * lift, .23)
        if section == 2 and not returning:
            s.play('violin', i*4 + .25, notes[3]+12, 3.8, .13, -.25)
        if section == 3 and j in (0, 2, 5):
            s.piano(i*4 + .06, NOTES[bar[0]]+12, 2.2, .32)
        if returning and section == 2 and j == 6:
            s.piano(i*4 + .12, 81, 3.8, .25)
    return s


def region(ice, battle):
    form = 'snow well hollow ice well snow' if ice else 'road arches answer flame light vow'
    s = Score(form, seed=28 if ice else 4)
    # Write the common piano bed first to keep even the human timing identical.
    for i, (notes, bar) in enumerate(s.bars):
        section, j = divmod(i, 8)
        dynamic = (.94, .98, .85, 1.07, 1.03, .86)[section]
        if ice:
            pattern = ('01.23.4.32..', '012.32.43.21', '0..1.2.43.2.', '012343543210',
                       '0.123.432.1.', '01.23.4..2..')[section]
        else:
            pattern = ('01234321', '012.4323', '012.3.21', '01234354', '01324321', '0.123.42')[section]
        if j == 7:
            pattern = '012.3.2.1...' if ice else '012.32..'
        s.roll(i, pattern, .44 * dynamic, .58 if ice else .74)
        # The high voice answers the opening in the last two ice phrases.
        up = 12 if ice and ((section == 5 and j in (2, 3)) or (section == 4 and j < 2)) else 0
        s.tune(i, (.69 if up else .90) * dynamic, up, double=.63 if up else 0,
               harmony=.32 if section in (1, 3, 4) else 0, triplets=ice)
        s.arc(i, (.18 if section in (0, 2, 5) else .26) * dynamic, section in (1, 3, 4))
        if ice and j in (0, 4, 6):
            s.play('glass', i*4 + 2/3, notes[4]+24, 4.0, .16, -.32)
        if not ice and j in (0, 2, 4, 6):
            s.play('hit', i*4, 60, 1, .095, .28)
        if j == 7:
            s.play('air', i*4 + 1, 60, 5.8, .063)
    if battle:
        propel(s, ice, False)
    return s


def propel(s, ice, boss):
    """Divided bows, rhythmic orchestral percussion and a responding horn line."""
    for i, (ch, bar) in enumerate(s.bars):
        section, j = divmod(i, 8)
        half = (section == 2 or (boss and section == 5))
        drive = (.82 if half else 1) * (1.12 if boss else .93) * (.86 if j == 7 else 1)
        beat = i * 4
        # Two weights of bow alternate against the half-time bass.
        step = 1/3 if ice else .5
        if ice:
            ost = '0..2.10..1.2' if half else ('0120.120.21.' if j % 2 else '0.10.20.12.1')
        else:
            ost = '0..2.1.2' if half else ('0.120.21' if j % 2 else '0102.120')
        if boss and not half:
            ost = ('020121020121' if j % 2 else '010210012.21') if ice else '02012010'
        if j == 7:
            ost = '0..2.1012...' if ice else '0.12.01.'
        for k, index in enumerate(ost):
            if index == '.':
                continue
            note = ch[int(index)]
            accent = 1 if k == 0 else .86 if k*step in (1.5, 2, 3) else .58
            s.play('bow' if k % 2 == 0 else 'bow2', beat + k*step, note, step * .83, .53*drive*accent, .14)
        if not half:
            accents = (2/3, 1+2/3, 2+1/3, 3+2/3) if ice else (.5, 1.5, 2.5, 3.5)
            for k in accents[::2 if (i+section) % 3 == 0 else 1]:
                s.play('short', beat + k, ch[4 if k < 2 else 3]+12, .42, .26*drive, -.34)
        bass = ch[0] - (12 if ch[0] >= 38 else 0)
        s.play('bass', beat, bass, 3.82, .43*drive)
        if (boss and not half) or (not boss and section in (1, 3, 4)):
            n = ch[2] if j % 2 == 0 else ch[3]
            s.play('horn', beat + (.0 if boss else .75), n, 2.8, (.52 if boss else .23)*drive, -.13)
            if boss and j % 2 == 0 and not half:
                s.play('horn', beat + 2.9, ch[4], .91, .23*drive, -.18)
        # Drum motifs leave space for ability and hit sounds. Pick-ups announce new phrases.
        times = (0, 2+2/3) if ice else (0, 1.5, 3)
        if boss and j % 2 == 1:
            times = (0, 2/3, 2, 3+1/3) if ice else (0, .75, 1.5, 2.5, 3)
        for offset in ((0, 3) if half else times):
            s.play('boom' if offset == 0 else 'drum', beat+offset, 60, 2.45,
                   (.94 if offset == 0 else .55)*drive)
        for offset in ((1, 3) if boss and not half else (2,)):
            s.play('skin', beat+offset, 55, 1.1, .46*drive, .18)
            s.play('snare', beat+offset+.012, 59, 1, (.38 if boss else .24)*drive, -.12)
        if j in (3, 7):
            for k in range(3):
                s.play('skin', beat+3+k*(step if ice else .25), 61-k*3, .52, (.18+.1*k)*drive, .25-.2*k)
        if j == 0:
            s.play('crash', beat, 59, 7, (.28 if boss else .16)*drive, -.13)
        if not ice and j in (1, 5):
            s.play('metal', beat+2, 55, 1.8, .085*drive, -.36)
        if not half and (section % 2 or j in (2, 3, 5, 6)):
            for k in ((1, 3) if j % 2 else (0, 2, 3)):
                s.play('shaker', beat+k+(2/3 if ice else .5), 60+(k % 2), .54, .041*drive, .29)


def guardian(ice):
    form = 'rift pursuit hollow crown giant snow ice crown' if ice else 'hammer anvil hearth giant flame anvil'
    s = Score(form, seed=49 if ice else 75)
    for i, (ch, bar) in enumerate(s.bars):
        section, j = divmod(i, 8)
        drop = section == 2 or (ice and section == 5)
        finale = section == (7 if ice else 5)
        s.tune(i, .87 if drop else 1.10, double=.2 if drop else .61,
               harmony=.42 if not drop else 0, triplets=ice)
        pattern = '012.3.4..2..' if ice else '012.4321'
        if not drop:
            pattern = ('012432012434' if j % 2 else '021342012343') if ice else '01234321'
        s.roll(i, pattern, .56 if not drop else .4, .37)
        s.arc(i, .24 if drop else .38, not drop)
        # The counterline rises through the final reprise, then returns to the opening register.
        if finale or section in (1, 3):
            for k, char in enumerate(bar):
                if char not in '-.' and (k == 0 or (k < 7 and bar[k+1] == '-')):
                    t = k//2 + (2/3 if ice else .5) * (k % 2)
                    s.play('violin', i*4+t-.13, NOTES[char], 1.14, .32, -.28)
            if finale and j in (0, 2, 4, 6):
                s.piano(i*4, NOTES[bar[0]]+12, 1.4, .53)
        if j == 0 and section % 2 == 0:
            s.play('gong', i*4, 60, 9.6, .32)
        if j == 7:
            s.play('air', i*4+1, 60, 6.5, .16)
        if not drop:
            # Short, octave-wide horn calls, with a full bar of breathing space in between.
            if j in (0, 2, 4, 6):
                for off, slot, length in ((0, 2, .87), (1.5, 3, .42), (2, 4, 1.65)):
                    s.play('horn', i*4+off, ch[slot]+12, length, .38 if finale else .29, .19)
            if j in (0, 4):
                s.play('boom', i*4, 54, 4, .93, -.12)
                s.play('skin', i*4, 50, 1.6, .55, .18)
            # A low piano pedal in an uneven grouping under the upper melody.
            for offset in ((0, 1+2/3, 3) if ice else (0, 1.5, 3)):
                s.piano(i*4+offset, ch[0]-12 if ch[0] >= 34 else ch[0], .68, .58 if offset == 0 else .46)
            for tick in ((1/3, 4/3, 7/3, 10/3) if ice else (.25, 1.25, 2.25, 3.25)):
                s.play('short', i*4+tick, ch[2]+12, .31, .19, -.28)
    propel(s, ice, True)
    # Let the piano come through unaccompanied at the centre of the boss fight.
    for bar in ([16, 40] if ice else [16]):
        s.events = [e for e in s.events if not (4*bar <= e.beat < 4*(bar+4))
                    or e.voice in ('piano', 'cello', 'violin', 'gong', 'bass')]
    return s


def critical():
    # A pedal shared by the two rooms, no moving third to contradict the main harmony.
    s = Score('hearth hearth', seed=15)
    for i in range(16):
        t = 4*i
        for k in range(4):
            w = (1, .80, .91, .73)[k] * (.92 + .06*(i % 4))
            s.play('pulse', t+k, 33, .66, w)
            s.play('pulse', t+k+.32, 40, .43, .49*w)
        s.play('cello', t-.13, 45, 4.16, .21 if i < 8 else .32, .21)
        if i % 4 != 3:
            s.piano(t+.01, 81 if i % 2 == 0 else 69, 1.33, .53)
            s.piano(t+1.5, 69, .82, .33)
        if i % 4 in (1, 3):
            s.play('glass', t+2.5, 81, 2.5, .20, -.3)
        if i >= 8:
            s.play('violin', t-.22, 69, 4.17, .19, -.25)
            s.piano(t+3, 57, .71, .34)
    return s


def arrange(name):
    if name in ('Camp', 'Settlement'):
        return quiet(name == 'Settlement')
    if name == 'Critical':
        return critical()
    area, state = name.split('_')
    ice = area == 'Depths'
    return guardian(ice) if state == 'Guardian' else region(ice, state == 'Encounter')
