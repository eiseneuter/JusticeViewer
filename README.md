# Justice Viewer

Document database and PDF workbench for extensive correspondence. Organise, tag and search thousands of documents, read them in a fast preview, and rotate, split, merge, convert, print and export them – all in one window, all on your own computer.

**[Download Justice Viewer 2.0](https://github.com/eiseneuter/JusticeViewer/releases/latest)** – installer for Windows 10/11, AppImage for Linux (Ubuntu 20.04 and newer).

| | |
|---|---|
| ![Full-text search](screenshots/1.jpg) | ![Tag filter in the light design](screenshots/2.jpg) |
| ![Sync comparison](screenshots/3.jpg) | ![Export notice](screenshots/4.jpg) |

The screenshots use invented sample documents.

## Features

- **Local database:** a folder of PDFs, images and text files is the database – no server, no import step, the files stay where they are.
- **Text recognition (OCR)** for scanned pages and photos in 16 languages, so scans become searchable too.
- **Search:** full-text search across all documents, combinable with inclusive and exclusive tags.
- **Tags** to sort documents into categories and filter them.
- **The workbench:** five work areas you drag documents into – Printer (a print queue), Collector (gather documents from different searches and export them together), Converter (images and office documents to PDF), Merger and Splitter.
- **Drag and drop** to import, and straight from the list into other apps.
- **Sync** with a second computer on your home network: encrypted, protected by a password, no cloud. A comparison dialog detects renamed, changed and missing documents and suggests what to do; decide one by one or with "All …". Nothing is deleted for good – removed documents go to the trash.
- Undo for deleting, renaming and importing.

## What's new in 2.0

Justice Viewer 2.0 is a complete rewrite of the Python/PyQt version in C++ with Qt 6 – same look, same handling, same features, plus:

- Faster start.
- Sync between two computers (see above).
- Light and dark design, switchable with one button.
- Unobtrusive notices that fade out instead of confirmation windows.
- Full keyboard operation: a consistent tab order and a clearly visible focus frame, also on the default button in dialogs.
- A calmer document list with type badges and a warning symbol for documents without text.
- Collapsing the preview (eye button or F4) leaves the list exactly where and as large as it was.
- Ready-made packages that bring everything along, including text recognition: a Windows installer and a Linux AppImage that runs without FUSE.

## Build

C++17, Qt 6.5 or newer (Widgets, Pdf, PrintSupport, Concurrent, Network), qpdf, CMake and Ninja; text recognition calls `tesseract`.

- Linux: `./build.sh` builds `build/JusticeViewer`; `packaging/linux/build-appimage.sh` builds the AppImage in an Ubuntu 20.04 container (needs Docker).
- Windows: see [WINDOWS_BUILD.md](WINDOWS_BUILD.md) and `packaging/windows/`.

Code comments and the build notes are in German.

## Third-party software

The packages include, among others, Qt 6 (LGPL-3.0, dynamically linked – the Qt libraries can be replaced), qpdf, OpenSSL and Tesseract OCR (Apache-2.0), each under its own licence.
