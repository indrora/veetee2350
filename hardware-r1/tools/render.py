import sys, subprocess, os, glob
def svg2png(svg, png, width=2400):
    import cairosvg
    cairosvg.svg2png(url=svg, write_to=png, output_width=width, background_color='white')
if __name__=='__main__':
    svg2png(sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv)>3 else 2400)
