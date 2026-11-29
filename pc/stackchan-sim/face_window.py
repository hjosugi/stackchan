"""StackChan の顔＋字幕＋入力欄のミニ窓（tkinter）。host側でチャットできる。

sim.py --gui から使う。tkinterは標準ライブラリだが、ヘッドレス環境では import が
失敗しうるので、このモジュールは GUI 起動時のみ読み込む（sim.py 側で遅延import）。
"""

import threading
import tkinter as tk
from tkinter.font import Font

W, H = 380, 320
FACE_CX, FACE_CY = W // 2, 90
PAGE_MS = 6000


class FaceWindow:
    def __init__(self, brain):
        self.brain = brain
        self.root = tk.Tk()
        self.root.title("StackChan (sim)")
        self.root.geometry(f"{W}x{H}")
        self.root.configure(bg="#101014")

        self.canvas = tk.Canvas(self.root, width=W, height=250, bg="#101014", highlightthickness=0)
        self.canvas.pack()

        entry_row = tk.Frame(self.root, bg="#101014")
        entry_row.pack(fill="x", padx=8, pady=6)
        self.entry = tk.Entry(entry_row, font=("", 14))
        self.entry.pack(side="left", fill="x", expand=True)
        self.entry.bind("<Return>", lambda _e: self._send())
        tk.Button(entry_row, text="はなす", command=self._send).pack(side="left", padx=6)
        self.entry.focus_set()

        self.speech = "こんにちは！ タイプして はなしかけてね"
        self.subtitle_font = Font(root=self.root, size=-16)
        self.page = 0
        self.blink = False
        self.busy = False
        self._blink_loop()
        self._draw_face()
        self.page_timer = self.root.after(PAGE_MS, self._advance_page)

    # --- 描画 ---
    def _mouth(self):
        mood = self.brain.mood
        x0, x1 = FACE_CX - 26, FACE_CX + 26
        y = FACE_CY + 34
        if mood > 0.2:  # わらい
            self.canvas.create_arc(x0, y - 16, x1, y + 12, start=200, extent=140,
                                   style="arc", outline="#e8e8ee", width=4)
        elif mood < -0.2:  # しょんぼり
            self.canvas.create_arc(x0, y, x1, y + 28, start=20, extent=140,
                                   style="arc", outline="#e8e8ee", width=4)
        else:  # ふつう
            self.canvas.create_line(x0, y, x1, y, fill="#e8e8ee", width=4)

    def _draw_face(self):
        c = self.canvas
        c.delete("all")
        # あたま
        c.create_oval(FACE_CX - 70, FACE_CY - 70, FACE_CX + 70, FACE_CY + 70,
                      outline="#3a3a44", width=2)
        # め（まばたき）
        for dx in (-30, 30):
            ex, ey = FACE_CX + dx, FACE_CY - 6
            if self.blink:
                c.create_line(ex - 12, ey, ex + 12, ey, fill="#e8e8ee", width=4)
            else:
                c.create_oval(ex - 12, ey - 16, ex + 12, ey + 16, fill="#e8e8ee", outline="")
        self._mouth()
        # Tk は日本語も実際の字幅で折り返す。3行ずつ画面下端に出す。
        rows = self._rows()
        lines = rows[self.page:self.page + 3]
        c.create_text(6, 248, text="\n".join(lines), anchor="sw", font=self.subtitle_font,
                      fill="#e8e8ee")

    def _rows(self):
        rows = []
        for paragraph in self.speech.split("\n"):
            line = ""
            for char in paragraph:
                if line and self.subtitle_font.measure(line + char) > W - 12:
                    rows.append(line)
                    line = ""
                line += char
            rows.append(line)
        return rows

    def _advance_page(self):
        self.page = self.page + 3 if self.page + 3 < len(self._rows()) else 0
        self._draw_face()
        self.page_timer = self.root.after(PAGE_MS, self._advance_page)

    def _blink_loop(self):
        self.blink = not self.blink
        self._draw_face()
        self.root.after(180 if self.blink else 2600, self._blink_loop)

    # --- 会話 ---
    def _send(self):
        if self.busy:
            return
        q = self.entry.get().strip()
        if not q:
            return
        self.entry.delete(0, "end")
        self.speech = "かんがえ中…"
        self.page = 0
        self._draw_face()
        self.busy = True
        threading.Thread(target=self._ask, args=(q,), daemon=True).start()

    def _ask(self, q):
        try:
            reply = self.brain.respond(q)
        except Exception as exc:  # noqa: BLE001  表示のため全部拾う
            reply = f"エラー: {exc}"
        self.root.after(0, lambda: self._show(reply))

    def _show(self, reply):
        self.speech = reply or "…"
        self.page = 0
        self.root.after_cancel(self.page_timer)
        self.page_timer = self.root.after(PAGE_MS, self._advance_page)
        self._draw_face()
        self.busy = False

    def run(self):
        self.root.mainloop()
