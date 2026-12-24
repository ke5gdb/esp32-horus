"""Follow a drifting 4FSK signal and hold its tones still, so that it can be decoded.

Every 50 ms it looks at how much power falls on four tones 270 Hz apart, for each
possible position, and picks the most likely smooth track (Viterbi) using the
following 1.5 s as well. Without a signal the track wanders, which does no harm.
"""
import numpy as np

RATE, SPACING = 50_000, 270
STEP = RATE // 20
WINDOW, HOP, FFT, BIN = 500, 250, 5000, 10
LAG = 30            # steps of look-ahead
MOVE = 4            # largest change per step, in bins: 800 Hz/s
PENALTY = 1.0
SMOOTH = 4          # steps; even, so that the average falls on the end of a block


class DriftFollower:
    def __init__(self, reach=4000, target=0):
        """Finds the middle of the tones within +-reach Hz, and moves it to target Hz."""
        self.centers = np.arange(-reach, reach + 1, BIN)
        tones = self.centers[:, None] + SPACING * np.array([-1.5, -0.5, 0.5, 1.5])
        self.bins = np.round(tones / BIN).astype(int) % FFT
        self.target = target
        self.window = np.hanning(WINDOW)
        self.score = np.zeros(len(self.centers))
        self.back, self.track, self.blocks = [], [], []
        self.rest = np.zeros(0, np.complex64)
        self.tail = np.zeros(WINDOW - HOP, np.complex64)
        self.phase, self.last = 0.0, None

    def _look(self, x):
        y = np.concatenate([self.tail, x])
        self.tail = y[-(WINDOW - HOP):]
        w = np.lib.stride_tricks.sliding_window_view(y, WINDOW)[::HOP] * self.window
        power = (np.abs(np.fft.fft(w, FFT, axis=1)) ** 2).sum(0)
        # The second part keeps the score sharp on strong signals, whose skirts would
        # otherwise count as signal too.
        noise = np.median(power[self.bins]) + 0.01 * power[self.bins].max() + 1e-12
        gain = power[self.bins].sum(1) / noise
        n, best, source = len(gain), self.score.copy(), np.arange(len(gain))
        for d in range(1, MOVE + 1):
            for s in (-d, d):
                other = np.full(n, -np.inf)
                if s > 0:
                    other[s:] = self.score[:-s]
                else:
                    other[:s] = self.score[-s:]
                other -= PENALTY * d * d
                better = other > best
                best[better] = other[better]
                source[better] = np.arange(n)[better] - s
        self.score = best + gain
        self.score -= self.score.max()
        self.back.append(source)

    def _settle(self, steps):
        """Position 'steps' before the newest block."""
        k = int(np.argmax(self.score))
        for source in self.back[::-1][:steps]:
            k = source[k]
        return self.centers[k]

    def __call__(self, x):
        """Returns finished samples, about 1.6 s behind, and their positions in Hz."""
        self.rest = np.concatenate([self.rest, x])
        out, where = [], []
        while len(self.rest) >= STEP:
            block, self.rest = self.rest[:STEP], self.rest[STEP:]
            self._look(block)
            self.blocks.append(block)
            if len(self.back) <= LAG:
                continue
            self.back = self.back[-LAG:]
            self.track = (self.track + [self._settle(LAG)])[-SMOOTH:]
            if len(self.track) < SMOOTH:
                continue
            f = float(np.mean(self.track))
            while len(self.blocks) > LAG + SMOOTH // 2:  # f belongs to the end of this block
                g = np.linspace(self.last if self.last is not None else f, f, STEP, endpoint=False)
                self.last = f
                p = self.phase + np.cumsum(self.target - g) / RATE
                self.phase = p[-1] % 1
                out.append(self.blocks.pop(0) * np.exp(2j * np.pi * p))
                where.append(f)
        return (np.concatenate(out) if out else np.zeros(0, np.complex64)), where
