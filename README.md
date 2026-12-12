# Reverse Blurring

A small C program that finds blurred areas in a picture and tries to make them sharp again.

## Goal

Many pictures have parts that someone blurred on purpose, for example a face, a plate or a text. This tool looks for those parts, marks them, and rebuilds the lost detail as well as it can. It shows several results side by side, so you can see which method does best on your picture.

## Purpose

- Show how much of a blurred area can be recovered.
- Compare different unblurring methods on the same image.
- Give a simple tool that works on a normal desktop picture file.

The result is always an estimate. Real information that is gone cannot come back.

## Packages required

Linux only. On Debian or Ubuntu:

```sh
sudo apt install build-essential pkg-config libgtk-3-dev
```

The program needs GTK3, Cairo and GdkPixbuf. They come with `libgtk-3-dev`.

## Build and run

```sh
make
./bin/reverse-blurring
```

Open a picture, then press Process. If the marks are wrong, draw your own box with Select zone.

## Command line

Give a file name to run without a window:

```sh
./bin/reverse-blurring photo.png
./bin/reverse-blurring --help
```

## Methods

- Wiener (spectral): works in the frequency domain.
- Richardson-Lucy: classic iterative method.
- TV regularised RL: the same, with a smoothing rule to hold noise down.
- Unsharp mask: simple sharpening of the edges.
- Motion (directional): for blur that follows one direction. It finds the direction first, and shows it with an arrow.

## V 0.0.1

### Features

- Single image processing
- Multi Image render
- Multi zone autoselect
- Single zone manual select
- 5 methods of unblurring (listed below)

### Methods

- Wiener (spectral)
- Richardson-Lucy
- TV regularised RL
- Unsharp mask
- Motion (directional)
