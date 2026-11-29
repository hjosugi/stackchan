type DeskContext = {
  lighting: {
    lightOn(name: string, r: number, g: number, b: number): void;
    lightOff(name: string): void;
  };
  ui: {
    drawer: { addDrawerButton(button: {
      key: string; label: string; callback(context: DeskContext): void;
    }): void };
    closeDrawer(): void;
    showBalloon(message: string): void;
  };
};

// Community Host v2.1.0 が MOD 読み込み時に渡す本体コンテキスト。
export function onContextCreated(robot: DeskContext) {
  let focusing = false;
  robot.ui.drawer.addDrawerButton({
    key: "personal-desk:focus",
    label: "集中・休憩",
    callback(context) {
      focusing = !focusing;
      context.ui.closeDrawer();
      if (focusing) context.lighting.lightOn("head", 0, 48, 28);
      else context.lighting.lightOff("head");
      context.ui.showBalloon(focusing ? "集中しています" : "休憩中です");
    },
  });
}
