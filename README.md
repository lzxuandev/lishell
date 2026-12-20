<div align="center">

# lishell

A minimal, fluid, and native desktop shell for Wayland written in C.


<br>

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/77ab5934-3b63-4171-b798-4c78abcfc0ad" />


<br>

</div>

## Overview

**lishell** is a native Wayland desktop shell built around fluid motion, adaptive interfaces, and intentional simplicity.

Inspired by the Dynamic Island, lishell transforms everyday desktop interactions into a compact, responsive experience.

No heavy GUI frameworks. No unnecessary visual clutter.

Just C and Wayland.


## Gallery

<table>
    <tr>
        <td width="50%" align="center">
            <img width="634" height="580" alt="image" src="https://github.com/user-attachments/assets/863e76f6-840a-4540-b848-d14d1b561695" />
            <br>
            <b>Music</b>
            <br>
            <sub>Sound, artwork, and motion.</sub>
        </td>
        <td width="50%" align="center">
           <img width="600" height="528" alt="image" src="https://github.com/user-attachments/assets/0e13ea33-0b6a-4aa0-aaec-685bf13bf333" />
            <br>
            <b>Control Center</b>
            <br>
            <sub>Your system at a glance.</sub>
        </td>
    </tr>
    <tr>
        <td width="50%" align="center">
          <img width="586" height="432" alt="image" src="https://github.com/user-attachments/assets/a8a79c22-5186-4d6f-aa36-54f301755b05" />
            <br>
            <b>Launcher</b>
            <br>
            <sub>Find what you need, instantly.</sub>
        </td>
        <td width="50%" align="center">
          <img width="1429" height="355" alt="image" src="https://github.com/user-attachments/assets/f03e89dd-b708-4c21-aa7f-e3ca9eb31f14" />
          <br>
            <b>Wallpaper</b>
            <br>
            <sub>A different view of your desktop.</sub>
        </td>
    </tr>
    <tr>
        <td width="50%" align="center">
          <img width="456" height="73" alt="image" src="https://github.com/user-attachments/assets/7042a4ec-7081-4def-8476-a7172935a9a4" />
            <br>
            <b>Capture</b>
            <br>
            <sub>Capture the moment.</sub>
        </td>
        <td width="50%" align="center">
<img width="577" height="220" alt="image" src="https://github.com/user-attachments/assets/897040cb-d8d3-4b1c-aa66-48a7d1583326" />
          <br>
            <b>Power</b>
            <br>
            <sub>Simple and intentional.</sub>
        </td>
    </tr>
</table>



## Installation

<details>
<summary>View build dependencies</summary>

- GCC
- GNU Make
- pkg-config
- Wayland
- wayland-protocols
- wlr-protocols
- Cairo
- Pango

</details>

### Build

```sh
git clone https://github.com/YOUR_USERNAME/lishell.git
cd lishell
make
```

### Run

```sh
make run
```

## Usage

| Command | Description |
| :--- | :--- |
| `lishell` | Start lishell |
| `lishell --music` | Open the Music Panel |
| `lishell --wallpaper` | Open the Wallpaper Picker |
| `lishell --capture` | Open the toolbar |
| `lishell --launcher` | Open the application Panel |


## Architecture

lishell is built on a shared Wayland backend with independent UI surfaces, native rendering, and event-driven system services.


| Component | Technology |
| :--- | :--- |
| Language | C |
| Display | Wayland |
| Surface management | Layer Shell |
| Rendering | Cairo |
| Typography | Pango |
| Audio | PipeWire |
| Music | MPD / MPRIS |
| Networking | NetworkManager |
| Bluetooth | BlueZ |
| Battery | UPower |

# Preview


https://github.com/user-attachments/assets/d0939482-101c-4251-a152-f30976c6653c






---
