import "../styles/tokens.css";
import "../assets/fonts.css";
import "../ui-kit/resize_seam.css";
import "../views/top_bar.css";
import "./workspace.css";

import { render } from "solid-js/web";
import { createAppState } from "../state/index";
import { AppShell } from "./app_shell";

export function mountApp(container: HTMLElement): () => void {
  return render(() => <AppShell app={createAppState()} />, container);
}

const root = document.getElementById("root");
if (root !== null) {
  mountApp(root);
}
