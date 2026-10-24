# The PCs in an N-player test, in player order. Player 0 is this PC and hosts.
RELAY_IP = '192.168.53.76'
BASE = 1260
HOSTS = [
    dict(key='local', name='MAIN', ip='192.168.53.76', side=5, color=4, spawn=5, ssh=None,
         dir='/e/Red Alert 2/game - Copy - Copy - Copy/Game'),
    dict(key='rhs', name='RHS', ip='192.168.53.50', side=6, color=6, spawn=1, ssh='SMALL@desktop-9k4ghj3',
         dir='//desktop-9k4ghj3/Users/SMALL/Desktop/RA3'),
    dict(key='h2k', name='H2K', ip='192.168.53.77', side=1, color=2, spawn=3, ssh='User@h2k-as912',
         dir='//h2k-as912/Users/User/Desktop/Shared'),
]

if __name__ == '__main__':
    import sys
    # hosts.py <field>: one line per host, for the shell scripts
    for h in HOSTS:
        print(h[sys.argv[1]] or '-')
